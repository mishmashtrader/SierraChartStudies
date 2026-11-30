// Daily MGI: Market Generated Information levels for the trading day.
//
// Plots:
//   ONH, ONL       Overnight (Globex open to RTH open) high and low, from the RTH open
//   PDH, PDL       Prior RTH high and low
//   IBH, IB Mid,   Initial balance and its extensions, once the IB is complete
//   IBL, IB x%
//   Open           RTH open
//   London Open    Price at the London open
//   OR High, Mid,  Opening range, once the OR is complete
//   Low
//
// The trading day starts at the Globex open, so the chart should use a
// 24-hour session. A bar that straddles a cutoff (Globex open, London open,
// RTH open, OR end, IB end, RTH close) is split at the cutoff using the
// chart's intraday records, so the levels are exact on tick, volume and
// range charts and on time bars longer than the opening range.

#include "sierrachart.h"

#include <vector>

SCDLLName("MishMashTrader Studies: Daily MGI")

enum MGISubgraphEnum
{
	SG_ONH = 0, SG_ONL, SG_PDH, SG_PDL,
	SG_IBH, SG_IBMID, SG_IBL, SG_IB_EXT_UP, SG_IB_EXT_DN,
	SG_OPEN, SG_LONDON_OPEN,
	SG_ORH, SG_ORMID, SG_ORL,
	MGI_NUM_SUBGRAPHS
};

enum MGIPhaseEnum
{
	PHASE_OVERNIGHT = 0,
	PHASE_RTH = 1,
	PHASE_POST_RTH = 2
};

// Session times as seconds since the Globex open, read once per call.
struct s_MGIConfig
{
	int GlobexOpenTime = 0;
	int LondonOpen = 0;
	int RTHOpen = 0;
	int RTHClose = 0;
	int ORSeconds = 0;
	int IBSeconds = 0;
	double IBExtension = 0;  // Fraction of the IB range
};

// Where a moment falls in the trading day. A bar whose start and end fall in
// different segments straddles a cutoff.
struct s_MGISegment
{
	int TradingDay = 0;
	MGIPhaseEnum Phase = PHASE_OVERNIGHT;
	bool AfterLondonOpen = false;
	bool InOR = false;
	bool InIB = false;

	bool operator==(const s_MGISegment& Right) const
	{
		return TradingDay == Right.TradingDay
			&& Phase == Right.Phase
			&& AfterLondonOpen == Right.AfterLondonOpen
			&& InOR == Right.InOR
			&& InIB == Right.InIB;
	}

	bool operator!=(const s_MGISegment& Right) const
	{
		return !(*this == Right);
	}
};

// Trading within one segment: a whole bar, or part of a bar split at a cutoff.
struct s_MGIPiece
{
	s_MGISegment Segment;
	int StartTime = 0;
	double Open = 0, High = 0, Low = 0;
};

// Running values for one trading day. Plain values only, so it can be copied
// cheaply to evaluate the bar that is still forming.
struct s_MGIState
{
	int TradingDay = 0;
	bool PartialDay = true;

	bool HavePriorDay = false;
	double PDH = 0, PDL = 0;

	bool OvernightHasData = false;
	double ONH = 0, ONL = 0;

	bool LondonStarted = false;
	double LondonOpen = 0;

	bool RTHStarted = false;
	double RTHOpen = 0, RTHHigh = 0, RTHLow = 0;

	// Mids and extensions are calculated once, when the range is set.
	bool ORDone = false;
	double ORHigh = 0, ORLow = 0, ORMid = 0;

	bool IBDone = false;
	double IBHigh = 0, IBLow = 0, IBMid = 0, IBExtensionUp = 0, IBExtensionDown = 0;
};

struct s_MGIData
{
	s_MGIState State;
	int CommittedThroughIndex = -1;
	std::vector<int> DayStartIndices;
};

/*==========================================================================*/
s_MGISegment MGI_GetSegment(const s_MGIConfig& Config, const SCDateTime& DateTime)
{
	const int Time = DateTime.GetTimeInSeconds();
	const int SinceGlobexOpen = (Time - Config.GlobexOpenTime + SECONDS_PER_DAY) % SECONDS_PER_DAY;

	s_MGISegment Segment;
	Segment.TradingDay = DateTime.GetDate() + (Time >= Config.GlobexOpenTime ? 1 : 0);
	Segment.AfterLondonOpen = SinceGlobexOpen >= Config.LondonOpen;

	if (SinceGlobexOpen >= Config.RTHClose)
		Segment.Phase = PHASE_POST_RTH;
	else if (SinceGlobexOpen >= Config.RTHOpen)
	{
		Segment.Phase = PHASE_RTH;
		Segment.InOR = SinceGlobexOpen - Config.RTHOpen < Config.ORSeconds;
		Segment.InIB = SinceGlobexOpen - Config.RTHOpen < Config.IBSeconds;
	}

	return Segment;
}

/*==========================================================================*/
// Splits a bar into pieces from its intraday records. Returns false if the
// records can't be read or don't match the bar, for example on a back
// adjusted continuous contract, and the bar is then used whole.
bool MGI_SplitBar(SCStudyInterfaceRef sc, const s_MGIConfig& Config, int BarIndex, std::vector<s_MGIPiece>& r_Pieces)
{
	s_IntradayRecord Record;
	double High = 0, Low = 0;

	for (int SubIndex = 0; ; ++SubIndex)
	{
		const IntradayFileLockActionEnum LockAction = (SubIndex == 0) ? IFLA_LOCK_READ_HOLD : IFLA_NO_CHANGE;

		if (!sc.ReadIntradayFileRecordForBarIndexAndSubIndex(BarIndex, SubIndex, Record, LockAction))
			break;

		if (Record.TotalVolume == 0)
			continue;

		const double RecordHigh = Record.GetHigh();
		const double RecordLow = Record.GetLow();
		const s_MGISegment Segment = MGI_GetSegment(Config, Record.DateTime);

		if (r_Pieces.empty() || r_Pieces.back().Segment != Segment)
		{
			if (r_Pieces.empty())
			{
				High = RecordHigh;
				Low = RecordLow;
			}

			r_Pieces.push_back({ Segment, Record.DateTime.GetTimeInSeconds(), Record.GetOpen(), RecordHigh, RecordLow });
		}

		s_MGIPiece& Piece = r_Pieces.back();
		Piece.High = max(Piece.High, RecordHigh);
		Piece.Low = min(Piece.Low, RecordLow);
		High = max(High, RecordHigh);
		Low = min(Low, RecordLow);
	}

	sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, Record, IFLA_RELEASE_AFTER_READ);

	const double Tolerance = (sc.TickSize > 0) ? sc.TickSize / 2.0 : 0.000001;

	if (r_Pieces.empty()
		|| fabs(High - sc.High[BarIndex]) > Tolerance
		|| fabs(Low - sc.Low[BarIndex]) > Tolerance)
	{
		r_Pieces.clear();
		return false;
	}

	return true;
}

/*==========================================================================*/
void MGI_ApplyPiece(SCStudyInterfaceRef sc, const s_MGIConfig& Config, const s_MGIPiece& Piece, s_MGIState& State)
{
	const s_MGISegment& Segment = Piece.Segment;

	// New trading day. The first day on the chart usually starts partway
	// through, so it is used only if it starts exactly at the Globex open.
	if (Segment.TradingDay != State.TradingDay)
	{
		s_MGIState NewDay;
		NewDay.TradingDay = Segment.TradingDay;
		NewDay.PartialDay = State.TradingDay == 0 && Piece.StartTime != Config.GlobexOpenTime;

		if (State.RTHStarted && !State.PartialDay)
		{
			NewDay.HavePriorDay = true;
			NewDay.PDH = State.RTHHigh;
			NewDay.PDL = State.RTHLow;
		}
		else
		{
			NewDay.HavePriorDay = State.HavePriorDay;
			NewDay.PDH = State.PDH;
			NewDay.PDL = State.PDL;
		}

		State = NewDay;
	}

	if (Segment.AfterLondonOpen && !State.LondonStarted)
	{
		State.LondonStarted = true;
		State.LondonOpen = Piece.Open;
	}

	if (Segment.Phase == PHASE_OVERNIGHT)
	{
		State.ONH = State.OvernightHasData ? max(State.ONH, Piece.High) : Piece.High;
		State.ONL = State.OvernightHasData ? min(State.ONL, Piece.Low) : Piece.Low;
		State.OvernightHasData = true;
	}
	else if (Segment.Phase == PHASE_RTH)
	{
		if (!State.RTHStarted)
		{
			State.RTHStarted = true;
			State.RTHOpen = Piece.Open;
			State.RTHHigh = State.ORHigh = State.IBHigh = Piece.High;
			State.RTHLow = State.ORLow = State.IBLow = Piece.Low;
		}

		State.RTHHigh = max(State.RTHHigh, Piece.High);
		State.RTHLow = min(State.RTHLow, Piece.Low);

		if (Segment.InOR)
		{
			State.ORHigh = max(State.ORHigh, Piece.High);
			State.ORLow = min(State.ORLow, Piece.Low);
		}
		else if (!State.ORDone)
		{
			State.ORDone = true;
			State.ORMid = sc.RoundToTickSize((State.ORHigh + State.ORLow) / 2.0);
		}

		if (Segment.InIB)
		{
			State.IBHigh = max(State.IBHigh, Piece.High);
			State.IBLow = min(State.IBLow, Piece.Low);
		}
		else if (!State.IBDone)
		{
			const double Extension = (State.IBHigh - State.IBLow) * Config.IBExtension;

			State.IBDone = true;
			State.IBMid = sc.RoundToTickSize((State.IBHigh + State.IBLow) / 2.0);
			State.IBExtensionUp = sc.RoundToTickSize(State.IBHigh + Extension);
			State.IBExtensionDown = sc.RoundToTickSize(State.IBLow - Extension);
		}
	}
}

/*==========================================================================*/
void MGI_ApplyBar(SCStudyInterfaceRef sc, const s_MGIConfig& Config, int BarIndex, s_MGIState& State)
{
	static thread_local std::vector<s_MGIPiece> Pieces;
	Pieces.clear();

	const s_MGISegment StartSegment = MGI_GetSegment(Config, sc.BaseDateTimeIn[BarIndex]);
	const bool StraddlesCutoff = BarIndex < sc.BaseDataEndDateTime.GetArraySize()
		&& MGI_GetSegment(Config, sc.BaseDataEndDateTime[BarIndex]) != StartSegment;

	if (!StraddlesCutoff || !MGI_SplitBar(sc, Config, BarIndex, Pieces))
		Pieces.push_back({ StartSegment, sc.BaseDateTimeIn[BarIndex].GetTimeInSeconds(), sc.Open[BarIndex], sc.High[BarIndex], sc.Low[BarIndex] });

	for (const s_MGIPiece& Piece : Pieces)
		MGI_ApplyPiece(sc, Config, Piece, State);

	// Write the bar's values. Zero hides a level.
	for (int SubgraphIndex = 0; SubgraphIndex < MGI_NUM_SUBGRAPHS; ++SubgraphIndex)
		sc.Subgraph[SubgraphIndex][BarIndex] = 0;

	if (State.PartialDay)
		return;

	auto Set = [&](int SubgraphIndex, double Value)
	{
		sc.Subgraph[SubgraphIndex][BarIndex] = static_cast<float>(Value);
	};

	if (State.HavePriorDay)
	{
		Set(SG_PDH, State.PDH);
		Set(SG_PDL, State.PDL);
	}

	if (State.LondonStarted)
		Set(SG_LONDON_OPEN, State.LondonOpen);

	if (!State.RTHStarted)
		return;

	if (State.OvernightHasData)
	{
		Set(SG_ONH, State.ONH);
		Set(SG_ONL, State.ONL);
	}

	Set(SG_OPEN, State.RTHOpen);

	if (State.ORDone)
	{
		Set(SG_ORH, State.ORHigh);
		Set(SG_ORL, State.ORLow);
		Set(SG_ORMID, State.ORMid);
	}

	if (State.IBDone)
	{
		Set(SG_IBH, State.IBHigh);
		Set(SG_IBL, State.IBLow);
		Set(SG_IBMID, State.IBMid);
		Set(SG_IB_EXT_UP, State.IBExtensionUp);
		Set(SG_IB_EXT_DN, State.IBExtensionDown);
	}
}

/*==========================================================================*/
void MGI_SetSubgraph(SCStudyInterfaceRef sc, int SubgraphIndex, const char* Name, COLORREF Color, SubgraphLineStyles LineStyle = LINESTYLE_SOLID, bool ShowLabel = true)
{
	SCSubgraphRef Subgraph = sc.Subgraph[SubgraphIndex];
	Subgraph.Name = Name;
	Subgraph.DrawStyle = DRAWSTYLE_DASH;
	Subgraph.LineStyle = LineStyle;
	Subgraph.LineWidth = 1;
	Subgraph.PrimaryColor = Color;
	Subgraph.DrawZeros = false;
	Subgraph.LineLabel = ShowLabel ? (LL_DISPLAY_NAME | LL_NAME_ALIGN_RIGHT | LL_NAME_ALIGN_CENTER) : 0;
}

/*==========================================================================*/
SCSFExport scsf_MGIDaily(SCStudyInterfaceRef sc)
{
	SCInputRef Input_GlobexOpenTime = sc.Input[0];
	SCInputRef Input_LondonOpenTime = sc.Input[1];
	SCInputRef Input_RTHOpenTime = sc.Input[2];
	SCInputRef Input_RTHCloseTime = sc.Input[3];
	SCInputRef Input_IBExtensionPercent = sc.Input[4];
	SCInputRef Input_OpeningRangeMinutes = sc.Input[5];
	SCInputRef Input_InitialBalanceMinutes = sc.Input[6];
	SCInputRef Input_DaysToDisplay = sc.Input[7];

	if (sc.SetDefaults)
	{
		sc.GraphName = "Daily MGI";
		sc.StudyDescription = "Market Generated Information: overnight and prior-day highs and lows, RTH open, London open, opening range and initial balance. Use a 24-hour session chart.";

		sc.AutoLoop = 0;
		sc.GraphRegion = 0;
		sc.ValueFormat = VALUEFORMAT_INHERITED;

		// Needed to read the intraday records of bars that straddle a cutoff.
		sc.MaintainAdditionalChartDataArrays = 1;

		const COLORREF LevelColor = RGB(192, 192, 192);

		MGI_SetSubgraph(sc, SG_ONH, "ONH", LevelColor);
		MGI_SetSubgraph(sc, SG_ONL, "ONL", LevelColor);
		MGI_SetSubgraph(sc, SG_PDH, "PDH", LevelColor);
		MGI_SetSubgraph(sc, SG_PDL, "PDL", LevelColor);

		MGI_SetSubgraph(sc, SG_IBH, "IBH", RGB(128, 255, 128));
		MGI_SetSubgraph(sc, SG_IBMID, "IB Mid", RGB(255, 255, 255), LINESTYLE_DASH, false);
		MGI_SetSubgraph(sc, SG_IBL, "IBL", RGB(255, 128, 128));
		MGI_SetSubgraph(sc, SG_IB_EXT_UP, "IB 50%", RGB(0, 255, 0), LINESTYLE_DOT);
		MGI_SetSubgraph(sc, SG_IB_EXT_DN, "IB 50%", RGB(255, 0, 0), LINESTYLE_DOT);

		MGI_SetSubgraph(sc, SG_OPEN, "Open", LevelColor);
		MGI_SetSubgraph(sc, SG_LONDON_OPEN, "London Open", RGB(255, 0, 128));

		MGI_SetSubgraph(sc, SG_ORH, "OR High", RGB(128, 255, 255));
		MGI_SetSubgraph(sc, SG_ORMID, "OR Mid", RGB(255, 255, 128), LINESTYLE_DASH, false);
		MGI_SetSubgraph(sc, SG_ORL, "OR Low", RGB(255, 192, 128));

		Input_GlobexOpenTime.Name = "Globex Open Time (Chart Time Zone)";
		Input_GlobexOpenTime.SetTime(18 * SECONDS_PER_HOUR);

		Input_LondonOpenTime.Name = "London Open Time";
		Input_LondonOpenTime.SetTime(3 * SECONDS_PER_HOUR);

		Input_RTHOpenTime.Name = "RTH Open Time";
		Input_RTHOpenTime.SetTime(9 * SECONDS_PER_HOUR + 30 * SECONDS_PER_MINUTE);

		Input_RTHCloseTime.Name = "RTH Close Time";
		Input_RTHCloseTime.SetTime(16 * SECONDS_PER_HOUR);

		Input_IBExtensionPercent.Name = "IB Extension %";
		Input_IBExtensionPercent.SetDouble(50.0);
		Input_IBExtensionPercent.SetDoubleLimits(1.0, 1000.0);

		Input_OpeningRangeMinutes.Name = "Opening Range Length (Minutes)";
		Input_OpeningRangeMinutes.SetInt(5);
		Input_OpeningRangeMinutes.SetIntLimits(1, 4 * MINUTES_PER_HOUR);

		Input_InitialBalanceMinutes.Name = "Initial Balance Length (Minutes)";
		Input_InitialBalanceMinutes.SetInt(60);
		Input_InitialBalanceMinutes.SetIntLimits(1, 6 * MINUTES_PER_HOUR);

		Input_DaysToDisplay.Name = "Number of Days to Display (0 = All)";
		Input_DaysToDisplay.SetInt(3);
		Input_DaysToDisplay.SetIntLimits(0, 10000);

		return;
	}

	s_MGIData* p_Data = static_cast<s_MGIData*>(sc.GetPersistentPointer(1));

	if (sc.LastCallToFunction)
	{
		delete p_Data;
		sc.SetPersistentPointer(1, nullptr);
		return;
	}

	if (p_Data == nullptr)
	{
		p_Data = new s_MGIData;
		sc.SetPersistentPointer(1, p_Data);
	}
	else if (sc.UpdateStartIndex == 0)
		*p_Data = s_MGIData();

	s_MGIConfig Config;
	Config.GlobexOpenTime = Input_GlobexOpenTime.GetTime();

	auto SinceGlobexOpen = [&](int Time)
	{
		return (Time - Config.GlobexOpenTime + SECONDS_PER_DAY) % SECONDS_PER_DAY;
	};

	Config.LondonOpen = SinceGlobexOpen(Input_LondonOpenTime.GetTime());
	Config.RTHOpen = SinceGlobexOpen(Input_RTHOpenTime.GetTime());
	Config.RTHClose = SinceGlobexOpen(Input_RTHCloseTime.GetTime());
	Config.ORSeconds = Input_OpeningRangeMinutes.GetInt() * SECONDS_PER_MINUTE;
	Config.IBSeconds = Input_InitialBalanceMinutes.GetInt() * SECONDS_PER_MINUTE;
	Config.IBExtension = Input_IBExtensionPercent.GetDouble() / 100.0;

	if (sc.UpdateStartIndex == 0)
	{
		SCString ExtensionName;
		ExtensionName.Format("IB %g%%", Input_IBExtensionPercent.GetDouble());
		sc.Subgraph[SG_IB_EXT_UP].Name = ExtensionName;
		sc.Subgraph[SG_IB_EXT_DN].Name = ExtensionName;
	}

	const int DaysToDisplay = Input_DaysToDisplay.GetInt();
	s_MGIState& State = p_Data->State;
	std::vector<int>& DayStarts = p_Data->DayStartIndices;

	// Closed bars are applied once and kept. The last bar is still forming,
	// so it is evaluated on a copy of the state on every update.
	for (int BarIndex = p_Data->CommittedThroughIndex + 1; BarIndex < sc.ArraySize; ++BarIndex)
	{
		if (BarIndex == sc.ArraySize - 1)
		{
			s_MGIState FormingBarState = State;
			MGI_ApplyBar(sc, Config, BarIndex, FormingBarState);
			break;
		}

		const int PriorTradingDay = State.TradingDay;
		MGI_ApplyBar(sc, Config, BarIndex, State);
		p_Data->CommittedThroughIndex = BarIndex;

		if (State.TradingDay == PriorTradingDay)
			continue;

		// A new day started on this bar. Clear the oldest day if there are
		// now more days than should be displayed.
		DayStarts.push_back(BarIndex);

		if (DaysToDisplay > 0 && static_cast<int>(DayStarts.size()) > DaysToDisplay)
		{
			for (int SubgraphIndex = 0; SubgraphIndex < MGI_NUM_SUBGRAPHS; ++SubgraphIndex)
			{
				for (int OldIndex = DayStarts[0]; OldIndex < DayStarts[1]; ++OldIndex)
					sc.Subgraph[SubgraphIndex][OldIndex] = 0;
			}

			DayStarts.erase(DayStarts.begin());
		}
	}
}
