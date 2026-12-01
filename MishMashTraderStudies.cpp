// MishMashTrader Studies: Daily MGI, MTF VWAP Levels, Risk Entry, VWAP Extensions
// Copyright (c) 2026 MishMashTrader
// Licensed under the MIT License. See the LICENSE file or https://opensource.org/licenses/MIT
//
// All four studies in one file. Copy it into Sierra Chart's ACS_Source folder and
// build it with Analysis >> Build Custom Studies DLL >> Remote Build.
// Each study is in its own namespace so helper names can't clash.

#include "sierrachart.h"
#include <vector>

SCDLLName("MishMashTrader Studies")

// ==========================================================================
// MGIDaily: Daily MGI
// ==========================================================================
namespace mmt_MGIDaily {
// ----- MishMashTraderDailyMGI.cpp
// Copyright (c) 2026 MishMashTrader
// Licensed under the MIT License. See the LICENSE file or https://opensource.org/licenses/MIT
//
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

// (moved to top) #include "sierrachart.h"

// (moved to top) #include <vector>

// (replaced by the shared SCDLLName) SCDLLName("MishMashTrader Studies")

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
}  // namespace mmt_MGIDaily

// ==========================================================================
// MTFVWAPLevels: MTF VWAP Levels
// ==========================================================================
namespace mmt_MTFVWAPLevels {
// ----- MishMashTraderMTFVWAPLevels.cpp
// Copyright (c) 2026 MishMashTrader
// Licensed under the MIT License. See the LICENSE file or https://opensource.org/licenses/MIT
//
// MTF VWAP Levels: plots Weekly, Monthly, Quarterly and Yearly VWAP levels on
// one chart, by reading them from the other charts in the chartbook.
//
// For each timeframe it reads one built-in Volume Weighted Average Price
// study, on a chart you pick, and draws eight lines:
// - the current period's VWAP and its +1 / -1 / +2 / -2 bands
// - the previous period's +1 / -1 band (PVAH / PVAL): the VWAP's own band
//   values on the last bar before it reset
// - the period's open: the open of the source chart's first bar of the period
//
// Each bar takes its values from the bar on the source chart that contains
// its date-time, the same matching the built-in Study Subgraph overlays use.
//
// Each timeframe can hide its current-period lines (VWAP and bands) and keep
// PVAH / PVAL and the open. A timeframe with no VWAP study picked is off.
//
// The work per bar is one bar lookup and up to eight copies per timeframe in
// use. The period lookups run once per source bar and once per period.

// (moved to top) #include "sierrachart.h"

// (replaced by the shared SCDLLName) SCDLLName("MishMashTrader Studies")

const int MTFVWAP_NUMBER_OF_TIMEFRAMES = 4;

// Line order within a timeframe. Subgraph = timeframe * 8 + line, so each
// timeframe's lines sit together in the Subgraphs list.
enum MTFVWAPLineEnum
{
	MTFVWAP_LINE_VWAP = 0,
	MTFVWAP_LINE_PLUS_1,
	MTFVWAP_LINE_MINUS_1,
	MTFVWAP_LINE_PLUS_2,
	MTFVWAP_LINE_MINUS_2,
	MTFVWAP_LINE_PVAH,
	MTFVWAP_LINE_PVAL,
	MTFVWAP_LINE_OPEN,
	MTFVWAP_LINES_PER_TIMEFRAME
};

// Input numbers. New inputs are only ever added at the end, so saved
// settings keep loading:
//   0 to 7    timeframe * 2:     unused (the old Enabled inputs)
//             timeframe * 2 + 1: VWAP Study
//   8 to 10   band numbers
//   11 to 14  Enable Current VWAP Levels, one per timeframe
//   15 to 19  group headings: one per timeframe, then Bands
int MTFVWAP_VWAPStudyInput(const int TimeframeIndex) { return TimeframeIndex * 2 + 1; }
const int MTFVWAP_BAND_1_NUMBER_INPUT = 8;
const int MTFVWAP_BAND_2_NUMBER_INPUT = 9;
const int MTFVWAP_PREVIOUS_BAND_NUMBER_INPUT = 10;
const int MTFVWAP_ENABLE_CURRENT_FIRST_INPUT = 11;
const int MTFVWAP_HEADER_FIRST_INPUT = 15;

// The source bar each line reads.
enum MTFVWAPSourceBarEnum
{
	MTFVWAP_BAR_CURRENT = 0,      // the bar containing this bar's date-time
	MTFVWAP_BAR_PREVIOUS_LAST,    // the last bar of the previous period
	MTFVWAP_BAR_PERIOD_FIRST,     // the first bar of the current period
	MTFVWAP_NUMBER_OF_SOURCE_BARS
};

const int MTFVWAP_LINE_SOURCE_BAR[MTFVWAP_LINES_PER_TIMEFRAME] =
{
	MTFVWAP_BAR_CURRENT, MTFVWAP_BAR_CURRENT, MTFVWAP_BAR_CURRENT, MTFVWAP_BAR_CURRENT, MTFVWAP_BAR_CURRENT,
	MTFVWAP_BAR_PREVIOUS_LAST, MTFVWAP_BAR_PREVIOUS_LAST,
	MTFVWAP_BAR_PERIOD_FIRST
};

// Input indexes of the built-in Volume Weighted Average Price study
// (Studies3.cpp, scsf_VolumeWeightedAveragePrice).
const int VWAP_TIME_PERIOD_TYPE_INPUT_INDEX = 3;
const int VWAP_TIME_PERIOD_LENGTH_INPUT_INDEX = 4;

/*==========================================================================*/
// The built-in VWAP's subgraphs: 0 is the VWAP, then the top and bottom of
// bands 1 to 4.
int MTFVWAP_GetTopBandSubgraphIndex(const int BandNumber)
{
	return BandNumber * 2 - 1;
}

/*==========================================================================*/
// First index in a sorted date-time array at or after DateTime.
int MTFVWAP_FindFirstIndexAtOrAfter(SCDateTimeArrayRef DateTimes, const int Size, const SCDateTime& DateTime)
{
	int Low = 0;
	int High = Size;
	while (Low < High)
	{
		const int Middle = (Low + High) / 2;
		if (DateTimes[Middle] < DateTime)
			Low = Middle + 1;
		else
			High = Middle;
	}

	return Low;
}

/*==========================================================================*/
// A group heading: an input with a single blank choice, as in Anchored VbP.
void MTFVWAP_SetHeader(SCInputRef Input_Header, const char* Title, int& r_DisplayOrder)
{
	Input_Header.Name.Format("========== %s ==========", Title);
	Input_Header.SetCustomInputStrings(" ");
	Input_Header.SetCustomInputIndex(0);
	Input_Header.DisplayOrder = r_DisplayOrder++;
}

/*==========================================================================*/
// Zeroes lines FirstLine to EndLine - 1 of one timeframe.
void MTFVWAP_ClearLines(SCStudyInterfaceRef sc, const int FirstSubgraphIndex, const int StartIndex, const int FirstLine, const int EndLine)
{
	for (int LineIndex = FirstLine; LineIndex < EndLine; ++LineIndex)
	{
		SCFloatArrayRef Output = sc.Subgraph[FirstSubgraphIndex + LineIndex].Data;
		for (int BarIndex = StartIndex; BarIndex < sc.ArraySize; ++BarIndex)
			Output[BarIndex] = 0;
	}
}

/*==========================================================================*/
// Fills one timeframe's lines, from FirstLine on, from the VWAP study on
// another chart. SourceSubgraphIndexes gives the VWAP subgraph for each line
// except the open, which comes from the chart's own bars. Returns false when
// the study or chart is not found, after clearing the lines.
bool MTFVWAP_CopyLines
( SCStudyInterfaceRef sc
, const int ChartNumber
, const int StudyID
, const int FirstSubgraphIndex
, const int* SourceSubgraphIndexes
, const int FirstLine
, const int StartIndex
)
{
	SCGraphData StudyData;
	sc.GetStudyArraysFromChartUsingID(ChartNumber, StudyID, StudyData);

	SCGraphData BaseData;
	sc.GetChartBaseData(ChartNumber, BaseData);

	SCDateTimeArray SourceDateTimes;
	sc.GetChartDateTimeArray(ChartNumber, SourceDateTimes);

	// Every source array is read up to the shortest one's size, so the loop
	// needs no further bounds checks.
	SCFloatArray* Sources[MTFVWAP_LINES_PER_TIMEFRAME] = {};
	int SourceSize = SourceDateTimes.GetArraySize();

	for (int LineIndex = 0; LineIndex < MTFVWAP_LINES_PER_TIMEFRAME && SourceSize > 0; ++LineIndex)
	{
		const int SubgraphIndex = SourceSubgraphIndexes[LineIndex];

		if (LineIndex == MTFVWAP_LINE_OPEN)
			Sources[LineIndex] = &BaseData[SC_OPEN];
		else if (SubgraphIndex < StudyData.GetArraySize())
			Sources[LineIndex] = &StudyData[SubgraphIndex];
		else
			SourceSize = 0;  // not the VWAP study, or not found

		if (Sources[LineIndex] != nullptr && Sources[LineIndex]->GetArraySize() < SourceSize)
			SourceSize = Sources[LineIndex]->GetArraySize();
	}

	if (SourceSize == 0)
	{
		MTFVWAP_ClearLines(sc, FirstSubgraphIndex, StartIndex, FirstLine, MTFVWAP_LINES_PER_TIMEFRAME);
		return false;
	}

	SCFloatArrayRef SourceVWAP = *Sources[MTFVWAP_LINE_VWAP];

	// The VWAP's own period, so periods start exactly where it resets. With
	// Ignore Time Period Type And Length on it never resets, so there are no
	// period lines.
	int TimePeriodType = 0;
	int TimePeriodLength = 0;
	int IgnoreTimePeriod = 0;
	sc.GetChartStudyInputInt(ChartNumber, StudyID, n_ACSIL::VWAP_IGNORE_TIME_PERIOD_TYPE_AND_LENGTH_INPUT_INDEX, IgnoreTimePeriod);

	const bool HasPeriod = !IgnoreTimePeriod
		&& sc.GetChartStudyInputInt(ChartNumber, StudyID, VWAP_TIME_PERIOD_TYPE_INPUT_INDEX, TimePeriodType)
		&& sc.GetChartStudyInputInt(ChartNumber, StudyID, VWAP_TIME_PERIOD_LENGTH_INPUT_INDEX, TimePeriodLength)
		&& TimePeriodLength > 0;

	SCFloatArray* Outputs[MTFVWAP_LINES_PER_TIMEFRAME];
	for (int LineIndex = 0; LineIndex < MTFVWAP_LINES_PER_TIMEFRAME; ++LineIndex)
		Outputs[LineIndex] = &sc.Subgraph[FirstSubgraphIndex + LineIndex].Data;

	// Many bars here fall inside one source bar, so the source bars to read
	// are only worked out when the source bar changes, and the period's first
	// bar only when the period changes.
	int LastSourceIndex = -2;
	SCDateTime CachedPeriodStart;
	int PeriodFirstIndex = 0;
	int SourceBarIndexes[MTFVWAP_NUMBER_OF_SOURCE_BARS] = { -1, -1, -1 };

	for (int BarIndex = StartIndex; BarIndex < sc.ArraySize; ++BarIndex)
	{
		int SourceIndex = sc.GetContainingIndexForDateTimeIndex(ChartNumber, BarIndex);
		if (SourceIndex >= SourceSize)
			SourceIndex = -1;

		if (SourceIndex != LastSourceIndex)
		{
			LastSourceIndex = SourceIndex;
			SourceBarIndexes[MTFVWAP_BAR_CURRENT] = SourceIndex;
			SourceBarIndexes[MTFVWAP_BAR_PREVIOUS_LAST] = -1;
			SourceBarIndexes[MTFVWAP_BAR_PERIOD_FIRST] = -1;

			if (SourceIndex >= 0 && HasPeriod)
			{
				const SCDateTime PeriodStart = sc.GetStartOfPeriodForDateTime(SourceDateTimes[SourceIndex], static_cast<unsigned int>(TimePeriodType), TimePeriodLength, 0);
				if (PeriodStart != CachedPeriodStart)
				{
					CachedPeriodStart = PeriodStart;
					PeriodFirstIndex = MTFVWAP_FindFirstIndexAtOrAfter(SourceDateTimes, SourceSize, PeriodStart);
				}

				// A period starting on the source chart's first bar may have
				// begun before the chart's data, so it is not a full period.
				// A zero VWAP on the previous period's last bar means it was
				// before the VWAP study's Start Date-Time.
				if (PeriodFirstIndex > 0)
				{
					SourceBarIndexes[MTFVWAP_BAR_PERIOD_FIRST] = PeriodFirstIndex;

					if (SourceVWAP[PeriodFirstIndex - 1] != 0)
						SourceBarIndexes[MTFVWAP_BAR_PREVIOUS_LAST] = PeriodFirstIndex - 1;
				}
			}
		}

		for (int LineIndex = FirstLine; LineIndex < MTFVWAP_LINES_PER_TIMEFRAME; ++LineIndex)
		{
			const int ValueIndex = SourceBarIndexes[MTFVWAP_LINE_SOURCE_BAR[LineIndex]];
			(*Outputs[LineIndex])[BarIndex] = (ValueIndex >= 0) ? (*Sources[LineIndex])[ValueIndex] : 0;
		}
	}

	return true;
}

/*==========================================================================*/
SCSFExport scsf_MTFVWAPLevels(SCStudyInterfaceRef sc)
{
	SCInputRef Input_Band1Number = sc.Input[MTFVWAP_BAND_1_NUMBER_INPUT];
	SCInputRef Input_Band2Number = sc.Input[MTFVWAP_BAND_2_NUMBER_INPUT];
	SCInputRef Input_PreviousBandNumber = sc.Input[MTFVWAP_PREVIOUS_BAND_NUMBER_INPUT];

	const char* TimeframeNames[MTFVWAP_NUMBER_OF_TIMEFRAMES] = { "Weekly", "Monthly", "Quarterly", "Yearly" };

	if (sc.SetDefaults)
	{
		sc.GraphName = "MTF VWAP Levels";
		sc.StudyDescription = "Plots the Weekly, Monthly, Quarterly and Yearly VWAP, its +/-1 and +/-2 bands, the previous period's +/-1 band (PVAH / PVAL) and the period open, read from built-in VWAP studies on other charts.";
		sc.GraphRegion = 0;
		sc.ValueFormat = VALUEFORMAT_INHERITED;
		sc.ScaleRangeType = SCALE_SAMEASREGION;
		sc.AutoLoop = 0;

		const char* TimeframeLetters[MTFVWAP_NUMBER_OF_TIMEFRAMES] = { "W", "M", "Q", "Y" };

		// Colours from the overlay setup this replaces.
		const COLORREF TimeframeColors[MTFVWAP_NUMBER_OF_TIMEFRAMES] =
		{
			RGB(255, 128, 0),   // Weekly: orange
			RGB(255, 0, 255),   // Monthly: magenta
			RGB(0, 255, 64),    // Quarterly: green
			RGB(0, 128, 255)    // Yearly: blue
		};

		const char* LineSuffixes[MTFVWAP_LINES_PER_TIMEFRAME] = { "-VWAP", "+1", "-1", "+2", "-2", "PVAH", "PVAL", "-Open" };

		for (int TimeframeIndex = 0; TimeframeIndex < MTFVWAP_NUMBER_OF_TIMEFRAMES; ++TimeframeIndex)
		{
			for (int LineIndex = 0; LineIndex < MTFVWAP_LINES_PER_TIMEFRAME; ++LineIndex)
			{
				// The Weekly VWAP and +/-1 (Line) and the opens (Dash) show
				// their history, in the Alternate line style. The rest run solid
				// from the last bar to the right edge.
				const bool IsWeeklyCurrent = TimeframeIndex == 0 && LineIndex <= MTFVWAP_LINE_MINUS_1;
				const bool IsOpen = LineIndex == MTFVWAP_LINE_OPEN;

				SCSubgraphRef Subgraph_Line = sc.Subgraph[TimeframeIndex * MTFVWAP_LINES_PER_TIMEFRAME + LineIndex];
				Subgraph_Line.Name.Format("%s%s", TimeframeLetters[TimeframeIndex], LineSuffixes[LineIndex]);
				Subgraph_Line.DrawStyle = IsWeeklyCurrent ? DRAWSTYLE_LINE : (IsOpen ? DRAWSTYLE_DASH : DRAWSTYLE_LINE_AT_LAST_BAR_TO_EDGE);
				Subgraph_Line.LineStyle = (IsWeeklyCurrent || IsOpen) ? LINESTYLE_ALTERNATE : LINESTYLE_SOLID;
				Subgraph_Line.LineWidth = 1;
				Subgraph_Line.PrimaryColor = TimeframeColors[TimeframeIndex];
				Subgraph_Line.DrawZeros = false;
				Subgraph_Line.LineLabel = LL_DISPLAY_NAME | LL_NAME_ALIGN_RIGHT | LL_NAME_ALIGN_CENTER;
			}
		}

		int DisplayOrder = 1;

		for (int TimeframeIndex = 0; TimeframeIndex < MTFVWAP_NUMBER_OF_TIMEFRAMES; ++TimeframeIndex)
		{
			MTFVWAP_SetHeader(sc.Input[MTFVWAP_HEADER_FIRST_INPUT + TimeframeIndex], TimeframeNames[TimeframeIndex], DisplayOrder);

			SCInputRef Input_EnableCurrent = sc.Input[MTFVWAP_ENABLE_CURRENT_FIRST_INPUT + TimeframeIndex];
			Input_EnableCurrent.Name = "Enable Current VWAP Levels";
			Input_EnableCurrent.SetYesNo(1);
			Input_EnableCurrent.DisplayOrder = DisplayOrder++;

			SCInputRef Input_VWAPStudy = sc.Input[MTFVWAP_VWAPStudyInput(TimeframeIndex)];
			Input_VWAPStudy.Name = "VWAP Study (Chart / Study)";
			Input_VWAPStudy.SetChartStudyValues(0, 0);  // nothing selected
			Input_VWAPStudy.DisplayOrder = DisplayOrder++;
		}

		MTFVWAP_SetHeader(sc.Input[MTFVWAP_HEADER_FIRST_INPUT + MTFVWAP_NUMBER_OF_TIMEFRAMES], "Bands", DisplayOrder);

		// With VWAP Variance bands at 0.5 / 1.0 / 1.5 / 2.0, one standard
		// deviation is band 2 and two are band 4.
		Input_Band1Number.Name = "+1 / -1 Band Number";
		Input_Band1Number.SetInt(2);
		Input_Band1Number.SetIntLimits(1, 4);
		Input_Band1Number.DisplayOrder = DisplayOrder++;

		Input_Band2Number.Name = "+2 / -2 Band Number";
		Input_Band2Number.SetInt(4);
		Input_Band2Number.SetIntLimits(1, 4);
		Input_Band2Number.DisplayOrder = DisplayOrder++;

		Input_PreviousBandNumber.Name = "PVAH / PVAL Band Number";
		Input_PreviousBandNumber.SetInt(2);
		Input_PreviousBandNumber.SetIntLimits(1, 4);
		Input_PreviousBandNumber.DisplayOrder = DisplayOrder++;

		return;
	}

	const int Band1TopIndex = MTFVWAP_GetTopBandSubgraphIndex(Input_Band1Number.GetInt());
	const int Band2TopIndex = MTFVWAP_GetTopBandSubgraphIndex(Input_Band2Number.GetInt());
	const int PreviousBandTopIndex = MTFVWAP_GetTopBandSubgraphIndex(Input_PreviousBandNumber.GetInt());

	// The VWAP subgraph each line reads. The open is read from the chart's
	// bars, not the VWAP study.
	const int SourceSubgraphIndexes[MTFVWAP_LINES_PER_TIMEFRAME] =
	{
		0,
		Band1TopIndex, Band1TopIndex + 1,
		Band2TopIndex, Band2TopIndex + 1,
		PreviousBandTopIndex, PreviousBandTopIndex + 1,
		-1
	};

	for (int TimeframeIndex = 0; TimeframeIndex < MTFVWAP_NUMBER_OF_TIMEFRAMES; ++TimeframeIndex)
	{
		const int FirstSubgraphIndex = TimeframeIndex * MTFVWAP_LINES_PER_TIMEFRAME;

		SCInputRef Input_VWAPStudy = sc.Input[MTFVWAP_VWAPStudyInput(TimeframeIndex)];
		const int ChartNumber = Input_VWAPStudy.GetChartNumber();
		const int StudyID = Input_VWAPStudy.GetStudyID();

		// A timeframe with no chart and study picked never touches another
		// chart. Its lines are cleared once on a full recalculation (changing
		// an input causes one), and new bars start at zero, so live updates
		// skip it entirely.
		if (ChartNumber <= 0 || StudyID <= 0)
		{
			if (sc.IsFullRecalculation)
				MTFVWAP_ClearLines(sc, FirstSubgraphIndex, 0, 0, MTFVWAP_LINES_PER_TIMEFRAME);

			continue;
		}

		// Hidden current-period lines (VWAP and bands) are cleared once, the
		// same way, and never copied.
		int FirstLine = MTFVWAP_LINE_VWAP;
		if (!sc.Input[MTFVWAP_ENABLE_CURRENT_FIRST_INPUT + TimeframeIndex].GetYesNo())
		{
			FirstLine = MTFVWAP_LINE_PVAH;
			if (sc.IsFullRecalculation)
				MTFVWAP_ClearLines(sc, FirstSubgraphIndex, 0, MTFVWAP_LINE_VWAP, FirstLine);
		}

		if (!MTFVWAP_CopyLines(sc, ChartNumber, StudyID, FirstSubgraphIndex, SourceSubgraphIndexes, FirstLine, sc.UpdateStartIndex)
			&& sc.IsFullRecalculation)
		{
			SCString Message;
			Message.Format("MTF VWAP Levels: %s VWAP study not found on chart #%d. Check VWAP Study under %s, and that the chart is open in this chartbook.",
				TimeframeNames[TimeframeIndex], ChartNumber, TimeframeNames[TimeframeIndex]);
			sc.AddMessageToLog(Message, 0);
		}
	}
}
}  // namespace mmt_MTFVWAPLevels

// ==========================================================================
// RiskEntry: Risk Entry
// ==========================================================================
namespace mmt_RiskEntry {
// ----- MishMashTraderRiskEntry.cpp
// Copyright (c) 2026 MishMashTrader
// Licensed under the MIT License. See the LICENSE file or https://opensource.org/licenses/MIT
//
// Risk Entry - MishMashTrader Studies
// Copyright (c) 2026 MishMashTrader
// Licensed under the MIT License. See the LICENSE file or https://opensource.org/licenses/MIT

// (moved to top) #include "sierrachart.h"

#pragma comment(lib, "user32.lib")  // GetKeyState, for the hotkey modifiers

// (replaced by the shared SCDLLName) SCDLLName("MishMashTrader Studies")

/*============================================================================
	Risk Entry

	Driven by hotkeys (set in the inputs, Ctrl+Shift by default). Sierra sends key
	presses only to the chart that has focus, so the study can be on any number of
	charts and only the chart you are on acts.
	The hotkeys are off while the study is hidden.
	Change Direction toggles between Long (the default) and Short. Execute submits
	a market order for the selected side, sized so that
	a stop just beyond the most recent swing low (long) or swing high (short)
	risks the specified dollar amount.
	The entry carries up to 4 limit targets at R multiples of the stop distance,
	each paired OCO with its own stop, or all covered by one common stop.
	Execute 0.5X does the same with the stop twice as far from the entry, so the
	same risk buys half the size, and the targets are R multiples of that wider stop.
	Add 1, while in a position, adds 1 contract at market with its own target 0.5R
	beyond the entry's first target and its own stop at the working stop's price.
	If no swing qualifies, the lowest low / highest high of recent bars is used.

	The stop for the selected side is shown as a horizontal line the user can drag.
	The line follows the swing until it is moved; once moved, its price is used
	as the stop until Default Stop is pressed or an entry is sent. While a
	position is open the line is hidden and the status text shows the position.
----------------------------------------------------------------------------*/

const int NUM_TARGETS = 4;

// Input numbers are fixed so settings saved on a chart carry over; DisplayOrder sets the order shown.
enum InputIndexEnum : int
{
	INPUT_ENABLED = 0,
	INPUT_RISK_AMOUNT = 1,
	INPUT_COMMISSION = 2,
	INPUT_SWING_STRENGTH = 3,
	INPUT_MAX_BARS_BACK = 4,
	INPUT_STOP_OFFSET = 5,
	INPUT_MIN_SWING_DISTANCE = 6,
	INPUT_MAX_QUANTITY = 7,
	INPUT_TARGET1_R = 8,
	INPUT_TARGET2_R = 9,
	INPUT_TARGET3_R = 10,
	INPUT_TARGET1_PERCENT = 11,
	INPUT_TARGET2_PERCENT = 12,
	// 13 and 14 were the Toggle / Execute button numbers; left unused so saved settings still line up.
	INPUT_ALLOW_ENTRY_WITH_POSITION = 15,
	INPUT_TEXT_HORIZONTAL = 16,
	INPUT_TEXT_VERTICAL = 17,
	INPUT_FIXED_LINE_BARS = 18,
	INPUT_DRAGGABLE_LINES = 19,
	// 20 was the Reset button number.
	INPUT_RESET_AFTER_ENTRY = 21,
	INPUT_TARGET4_R = 22,
	INPUT_TARGET3_PERCENT = 23,
	INPUT_COMMON_STOP = 24,
	INPUT_HEADING_GENERAL = 25,
	INPUT_HEADING_RISK = 26,
	INPUT_HEADING_STOP = 27,
	INPUT_HEADING_TARGETS = 28,
	INPUT_HEADING_HOTKEYS = 29,
	INPUT_HEADING_DISPLAY = 30,
	INPUT_TEXT_RIGHT_SIDE = 31,
	INPUT_FALLBACK_STOP = 32,
	INPUT_FALLBACK_BARS = 33,
	// 34 and 35 were the Execute 0.5X / Add 1 button numbers.
	INPUT_HOTKEY_MODIFIER = 36,
	INPUT_KEY_TOGGLE = 37,
	INPUT_KEY_EXECUTE = 38,
	INPUT_KEY_HALF_SIZE = 39,
	INPUT_KEY_ADD = 40,
	INPUT_KEY_RESET = 41,
};

// Persistent variable keys.
enum PersistentIntEnum : int
{
	PI_STATUS_TEXT_LINE = 1,
	PI_LONG_LINE_NUMBER = 2,
	PI_SHORT_LINE_NUMBER = 3,
	PI_LONG_LINE_IS_MANUAL = 4,
	PI_SHORT_LINE_IS_MANUAL = 5,
	PI_SELECTED_DIRECTION = 6,
	PI_ENTRY_DIRECTION = 7,
	PI_WAS_IN_POSITION = 8,
};

enum PersistentDoubleEnum : int
{
	PD_LONG_LINE_LAST_PRICE = 1,
	PD_SHORT_LINE_LAST_PRICE = 2,
	PD_ENTRY_STOP = 3,
	PD_ENTRY_TARGET1 = 4,  // first target price of the entry, for Add 1
	PD_ENTRY_ONE_R = 5,    // entry to stop distance of the entry, for Add 1
	PD_LAST_ORDER_KEY_TIME = 6,  // when an order hotkey last fired, to ignore key auto-repeat
	PD_LAST_IGNORED_LOG_TIME = 7,  // when an ignored repeat was last logged, so a held key logs once
};

const int PS_LAST_STATUS_TEXT = 1;  // persistent SCString key

enum TradeDirectionEnum : int
{
	DIRECTION_LONG = 1,
	DIRECTION_SHORT = -1
};

struct s_RiskEntryPlan
{
	bool IsValid = false;
	SCString InvalidReason;

	bool HasStop = false;  // StopPrice is set, even if the plan can't be sent (so the line can still be dragged)
	bool IsManualStop = false;
	bool IsFallbackStop = false;  // no swing found, so the lowest low / highest high of recent bars is used
	double EntryPrice = 0.0;
	double SwingPrice = 0.0;
	double StopPrice = 0.0;
	double RiskPerContract = 0.0;
	int TotalQuantity = 0;

	double TargetPrices[NUM_TARGETS] = {};
	int TargetQuantities[NUM_TARGETS] = {};
};

/*==========================================================================*/
// Returns the bar index of the most recent swing low (FindLow = true) or swing
// high whose price is beyond EntryPrice by at least MinimumDistance. A swing low
// is a bar whose Low is strictly lower than the Strength bars before it and no
// higher than the Strength bars after it. Returns -1 if none is found.
int RiskEntry_FindSwing(SCStudyInterfaceRef sc, bool FindLow, int Strength, int MaxBarsBack, double EntryPrice, double MinimumDistance)
{
	const int LastIndex = sc.ArraySize - 1;
	const int EarliestIndex = max(Strength, LastIndex - MaxBarsBack);

	for (int BarIndex = LastIndex - Strength; BarIndex >= EarliestIndex; --BarIndex)
	{
		const double Price = FindLow ? sc.Low[BarIndex] : sc.High[BarIndex];

		if (FindLow && Price > EntryPrice - MinimumDistance)
			continue;

		if (!FindLow && Price < EntryPrice + MinimumDistance)
			continue;

		bool IsSwing = true;

		for (int Offset = 1; Offset <= Strength && IsSwing; ++Offset)
		{
			const double Before = FindLow ? sc.Low[BarIndex - Offset] : sc.High[BarIndex - Offset];
			const double After = FindLow ? sc.Low[BarIndex + Offset] : sc.High[BarIndex + Offset];

			if (FindLow)
				IsSwing = Price < Before && Price <= After;
			else
				IsSwing = Price > Before && Price >= After;
		}

		if (IsSwing)
			return BarIndex;
	}

	return -1;
}

/*==========================================================================*/
// FixedStopPrice is the stop line's price, or 0 to find the swing now. IsDraggedLine
// marks it as a stop the user moved, which the status and log show as "(line)".
// StopMultiplier widens the stop: 2 puts it twice as far from the entry as the line (Execute 0.5X).
s_RiskEntryPlan RiskEntry_BuildPlan(SCStudyInterfaceRef sc, int Direction, double FixedStopPrice, bool IsDraggedLine, int StopMultiplier = 1)
{
	SCInputRef Input_RiskAmount = sc.Input[INPUT_RISK_AMOUNT];
	SCInputRef Input_CommissionPerContract = sc.Input[INPUT_COMMISSION];
	SCInputRef Input_SwingStrength = sc.Input[INPUT_SWING_STRENGTH];
	SCInputRef Input_MaxBarsBack = sc.Input[INPUT_MAX_BARS_BACK];
	SCInputRef Input_StopOffsetInTicks = sc.Input[INPUT_STOP_OFFSET];
	SCInputRef Input_MinimumStopDistanceInTicks = sc.Input[INPUT_MIN_SWING_DISTANCE];
	SCInputRef Input_MaximumQuantity = sc.Input[INPUT_MAX_QUANTITY];
	SCInputRef Input_Target1RMultiple = sc.Input[INPUT_TARGET1_R];
	SCInputRef Input_Target2RMultiple = sc.Input[INPUT_TARGET2_R];
	SCInputRef Input_Target3RMultiple = sc.Input[INPUT_TARGET3_R];
	SCInputRef Input_Target1Percent = sc.Input[INPUT_TARGET1_PERCENT];
	SCInputRef Input_Target2Percent = sc.Input[INPUT_TARGET2_PERCENT];
	SCInputRef Input_Target4RMultiple = sc.Input[INPUT_TARGET4_R];
	SCInputRef Input_Target3Percent = sc.Input[INPUT_TARGET3_PERCENT];
	SCInputRef Input_UseFallbackStop = sc.Input[INPUT_FALLBACK_STOP];
	SCInputRef Input_FallbackLookback = sc.Input[INPUT_FALLBACK_BARS];

	s_RiskEntryPlan Plan;

	const double TickSize = sc.TickSize;
	const double CurrencyValuePerTick = sc.CurrencyValuePerTick;

	if (TickSize <= 0.0 || CurrencyValuePerTick <= 0.0)
	{
		Plan.InvalidReason = "Tick size or currency value per tick is not set for the symbol";
		return Plan;
	}

	// A market buy fills near the Ask and a market sell near the Bid.
	Plan.EntryPrice = (Direction == DIRECTION_LONG) ? sc.Ask : sc.Bid;
	if (Plan.EntryPrice == 0.0)
		Plan.EntryPrice = sc.LastTradePrice;

	if (Plan.EntryPrice == 0.0)
	{
		Plan.InvalidReason = "No current price";
		return Plan;
	}

	if (FixedStopPrice > 0.0)
	{
		Plan.IsManualStop = IsDraggedLine;
		Plan.StopPrice = sc.RoundToTickSize(FixedStopPrice);
	}
	else
	{
		const double MinimumDistance = Input_MinimumStopDistanceInTicks.GetInt() * TickSize;

		const int SwingIndex = RiskEntry_FindSwing(sc, Direction == DIRECTION_LONG, Input_SwingStrength.GetInt(), Input_MaxBarsBack.GetInt(), Plan.EntryPrice, MinimumDistance);

		if (SwingIndex >= 0)
			Plan.SwingPrice = (Direction == DIRECTION_LONG) ? sc.Low[SwingIndex] : sc.High[SwingIndex];
		else if (Input_UseFallbackStop.GetYesNo())
		{
			// Lowest low (long) or highest high (short) of the recent bars, kept at
			// least the minimum distance beyond price.
			const int FirstIndex = max(0, sc.ArraySize - Input_FallbackLookback.GetInt());

			Plan.SwingPrice = (Direction == DIRECTION_LONG)
				? sc.GetLowest(sc.Low, sc.ArraySize - 1, sc.ArraySize - FirstIndex)
				: sc.GetHighest(sc.High, sc.ArraySize - 1, sc.ArraySize - FirstIndex);

			if (Direction == DIRECTION_LONG)
				Plan.SwingPrice = min(Plan.SwingPrice, Plan.EntryPrice - MinimumDistance);
			else
				Plan.SwingPrice = max(Plan.SwingPrice, Plan.EntryPrice + MinimumDistance);

			Plan.IsFallbackStop = true;
		}
		else
		{
			Plan.InvalidReason = (Direction == DIRECTION_LONG) ? "No swing low found below price" : "No swing high found above price";
			return Plan;
		}

		const double StopOffset = Input_StopOffsetInTicks.GetInt() * TickSize;
		Plan.StopPrice = sc.RoundToTickSize(Plan.SwingPrice - Direction * StopOffset);
	}

	Plan.HasStop = true;

	double StopDistance = (Plan.EntryPrice - Plan.StopPrice) * Direction;

	if (StopDistance / TickSize < 0.5)
	{
		Plan.InvalidReason = (Direction == DIRECTION_LONG) ? "Stop is not below price" : "Stop is not above price";
		return Plan;
	}

	if (StopMultiplier > 1)
	{
		Plan.StopPrice = sc.RoundToTickSize(Plan.EntryPrice - Direction * StopMultiplier * StopDistance);
		StopDistance = (Plan.EntryPrice - Plan.StopPrice) * Direction;
	}

	const double StopDistanceInTicks = StopDistance / TickSize;

	Plan.RiskPerContract = StopDistanceInTicks * CurrencyValuePerTick + Input_CommissionPerContract.GetFloat();

	if (Plan.RiskPerContract <= 0.0)
	{
		Plan.InvalidReason = "Risk per contract is zero";
		return Plan;
	}

	// Small epsilon so that an exact division is not lost to floating point error.
	Plan.TotalQuantity = static_cast<int>(floor(Input_RiskAmount.GetFloat() / Plan.RiskPerContract + 1e-9));

	if (Plan.TotalQuantity > Input_MaximumQuantity.GetInt())
		Plan.TotalQuantity = Input_MaximumQuantity.GetInt();

	if (Plan.TotalQuantity < 1)
	{
		Plan.InvalidReason.Format("Risk amount is less than the risk of 1 contract (%.2f)", Plan.RiskPerContract);
		return Plan;
	}

	const float RMultiples[NUM_TARGETS] = { Input_Target1RMultiple.GetFloat(), Input_Target2RMultiple.GetFloat(), Input_Target3RMultiple.GetFloat(), Input_Target4RMultiple.GetFloat() };

	for (int TargetIndex = 0; TargetIndex < NUM_TARGETS; ++TargetIndex)
		Plan.TargetPrices[TargetIndex] = sc.RoundToTickSize(Plan.EntryPrice + Direction * RMultiples[TargetIndex] * StopDistance);

	// Split the quantity by percentage, rounding down, then hand any remainder
	// to the nearest targets first so small positions still have a target.
	// The last target gets whatever percentage the others leave. If the others
	// add up to more than 100, the later ones are cut back.
	int Percents[NUM_TARGETS] = { Input_Target1Percent.GetInt(), Input_Target2Percent.GetInt(), Input_Target3Percent.GetInt(), 0 };

	int RemainingPercent = 100;
	for (int TargetIndex = 0; TargetIndex < NUM_TARGETS - 1; ++TargetIndex)
	{
		Percents[TargetIndex] = min(Percents[TargetIndex], RemainingPercent);
		RemainingPercent -= Percents[TargetIndex];
	}
	Percents[NUM_TARGETS - 1] = RemainingPercent;

	int AssignedQuantity = 0;
	for (int TargetIndex = 0; TargetIndex < NUM_TARGETS; ++TargetIndex)
	{
		Plan.TargetQuantities[TargetIndex] = Plan.TotalQuantity * Percents[TargetIndex] / 100;
		AssignedQuantity += Plan.TargetQuantities[TargetIndex];
	}

	for (int TargetIndex = 0; AssignedQuantity < Plan.TotalQuantity; TargetIndex = (TargetIndex + 1) % NUM_TARGETS)
	{
		if (Percents[TargetIndex] <= 0)
			continue;

		++Plan.TargetQuantities[TargetIndex];
		++AssignedQuantity;
	}

	Plan.IsValid = true;
	return Plan;
}

/*==========================================================================*/
// Only calls UseTool when the text changed, since the study runs on every chart update.
void RiskEntry_DrawStatusText(SCStudyInterfaceRef sc, const SCString& Text)
{
	SCSubgraphRef Subgraph_StatusText = sc.Subgraph[2];
	SCInputRef Input_TextHorizontalPosition = sc.Input[INPUT_TEXT_HORIZONTAL];
	SCInputRef Input_TextVerticalPosition = sc.Input[INPUT_TEXT_VERTICAL];
	SCInputRef Input_TextOnRightSide = sc.Input[INPUT_TEXT_RIGHT_SIDE];

	int& r_TextLineNumber = sc.GetPersistentInt(PI_STATUS_TEXT_LINE);
	SCString& r_LastText = sc.GetPersistentSCString(PS_LAST_STATUS_TEXT);

	// Drawn again if it was deleted from the chart.
	if (r_TextLineNumber != 0 && sc.ChartDrawingExists(sc.ChartNumber, r_TextLineNumber) == 0)
		r_TextLineNumber = 0;

	if (r_TextLineNumber != 0 && !sc.IsFullRecalculation && r_LastText == Text)
		return;

	s_UseTool Tool;
	Tool.Clear();
	Tool.ChartNumber = sc.ChartNumber;
	Tool.DrawingType = DRAWING_TEXT;
	Tool.Region = sc.GraphRegion;
	// On the right side the position is counted in from the right edge and the text is right-aligned.
	if (Input_TextOnRightSide.GetYesNo())
	{
		Tool.BeginDateTime = static_cast<int>(CHART_DRAWING_MAX_HORIZONTAL_AXIS_RELATIVE_POSITION) + 1 - Input_TextHorizontalPosition.GetInt();
		Tool.TextAlignment = DT_RIGHT;
	}
	else
	{
		Tool.BeginDateTime = Input_TextHorizontalPosition.GetInt();
		Tool.TextAlignment = DT_LEFT;
	}

	Tool.BeginValue = static_cast<float>(Input_TextVerticalPosition.GetInt());
	Tool.UseRelativeVerticalValues = true;
	Tool.Color = Subgraph_StatusText.PrimaryColor;
	Tool.FontSize = Subgraph_StatusText.LineWidth;
	Tool.FontBold = true;
	Tool.Text = Text;
	Tool.AddMethod = UTAM_ADD_OR_ADJUST;

	if (r_TextLineNumber != 0)
		Tool.LineNumber = r_TextLineNumber;

	if (sc.UseTool(Tool) > 0)
	{
		r_TextLineNumber = Tool.LineNumber;
		r_LastText = Text;
	}
}

/*==========================================================================*/
void RiskEntry_DeleteStatusText(SCStudyInterfaceRef sc)
{
	int& r_TextLineNumber = sc.GetPersistentInt(PI_STATUS_TEXT_LINE);

	if (r_TextLineNumber != 0)
		sc.DeleteACSChartDrawing(sc.ChartNumber, TOOL_DELETE_CHARTDRAWING, r_TextLineNumber);

	r_TextLineNumber = 0;
	sc.GetPersistentSCString(PS_LAST_STATUS_TEXT) = "";
}

/*==========================================================================*/
// IncludeTargets adds the target prices and quantities, used for the Message Log.
SCString RiskEntry_DescribePlan(SCStudyInterfaceRef sc, const char* Label, const s_RiskEntryPlan& Plan, bool IncludeTargets)
{
	SCString Text;

	if (!Plan.IsValid)
	{
		Text.Format("%s: %s", Label, Plan.InvalidReason.GetChars());

		if (Plan.HasStop)
		{
			SCString StopText;
			StopText.Format("\nStop %s%s", sc.FormatGraphValue(Plan.StopPrice, sc.BaseGraphValueFormat).GetChars(), Plan.IsManualStop ? " (line)" : "");
			Text += StopText;
		}

		return Text;
	}

	SCString StopSource;
	if (Plan.IsManualStop)
		StopSource = " (line)";
	else if (Plan.IsFallbackStop)
		StopSource.Format(" (no swing, %d-bar %s)", sc.Input[INPUT_FALLBACK_BARS].GetInt(), Plan.EntryPrice > Plan.StopPrice ? "low" : "high");

	Text.Format("%s: %d @ ~%s  Stop %s%s  Risk $%.2f"
		, Label
		, Plan.TotalQuantity
		, sc.FormatGraphValue(Plan.EntryPrice, sc.BaseGraphValueFormat).GetChars()
		, sc.FormatGraphValue(Plan.StopPrice, sc.BaseGraphValueFormat).GetChars()
		, StopSource.GetChars()
		, Plan.TotalQuantity * Plan.RiskPerContract);

	if (!IncludeTargets)
		return Text;

	SCString Targets;
	Targets.Format("  T %s / %s / %s / %s (%d/%d/%d/%d)"
		, sc.FormatGraphValue(Plan.TargetPrices[0], sc.BaseGraphValueFormat).GetChars()
		, sc.FormatGraphValue(Plan.TargetPrices[1], sc.BaseGraphValueFormat).GetChars()
		, sc.FormatGraphValue(Plan.TargetPrices[2], sc.BaseGraphValueFormat).GetChars()
		, sc.FormatGraphValue(Plan.TargetPrices[3], sc.BaseGraphValueFormat).GetChars()
		, Plan.TargetQuantities[0], Plan.TargetQuantities[1], Plan.TargetQuantities[2], Plan.TargetQuantities[3]);

	Text += Targets;
	return Text;
}

/*==========================================================================*/
// Returns true if the order was accepted.
bool RiskEntry_SubmitEntry(SCStudyInterfaceRef sc, int Direction, double FixedStopPrice, bool IsDraggedLine, int StopMultiplier)
{
	SCInputRef Input_AllowEntryWithPosition = sc.Input[INPUT_ALLOW_ENTRY_WITH_POSITION];

	const bool IsHalfSize = StopMultiplier > 1;
	const char* Label = (Direction == DIRECTION_LONG) ? (IsHalfSize ? "Buy 0.5X" : "Buy") : (IsHalfSize ? "Sell 0.5X" : "Sell");

	if (sc.ChartIsDownloadingHistoricalData(sc.ChartNumber))
	{
		sc.AddMessageToLog("Risk Entry: not sending order while historical data is downloading.", 1);
		return false;
	}

	s_SCPositionData PositionData;
	sc.GetTradePosition(PositionData);

	if (!Input_AllowEntryWithPosition.GetYesNo()
		&& (PositionData.PositionQuantity != 0 || PositionData.WorkingOrdersExist))
	{
		sc.AddMessageToLog("Risk Entry: position or working orders exist. Entry not sent.", 1);
		return false;
	}

	const s_RiskEntryPlan Plan = RiskEntry_BuildPlan(sc, Direction, FixedStopPrice, IsDraggedLine, StopMultiplier);

	if (!Plan.IsValid)
	{
		SCString Message;
		Message.Format("Risk Entry: %s not sent. %s", Label, Plan.InvalidReason.GetChars());
		sc.AddMessageToLog(Message, 1);
		return false;
	}

	s_SCNewOrder NewOrder;
	NewOrder.OrderQuantity = Plan.TotalQuantity;
	NewOrder.OrderType = SCT_ORDERTYPE_MARKET;
	NewOrder.TimeInForce = SCT_TIF_GOOD_TILL_CANCELED;
	NewOrder.TextTag = "Risk Entry";

	// Each OCO group pairs one limit target with a stop at the swing price,
	// or, with the common stop input on, all targets share one Stop All order.
	// Groups with zero quantity are left out and the later groups move up.
	const bool UseCommonStop = sc.Input[INPUT_COMMON_STOP].GetYesNo() != 0;

	double* TargetPriceFields[NUM_TARGETS] = { &NewOrder.Target1Price, &NewOrder.Target2Price, &NewOrder.Target3Price, &NewOrder.Target4Price };
	double* StopPriceFields[NUM_TARGETS] = { &NewOrder.Stop1Price, &NewOrder.Stop2Price, &NewOrder.Stop3Price, &NewOrder.Stop4Price };
	double* GroupQuantityFields[NUM_TARGETS] = { &NewOrder.OCOGroup1Quantity, &NewOrder.OCOGroup2Quantity, &NewOrder.OCOGroup3Quantity, &NewOrder.OCOGroup4Quantity };

	int GroupIndex = 0;
	for (int TargetIndex = 0; TargetIndex < NUM_TARGETS; ++TargetIndex)
	{
		if (Plan.TargetQuantities[TargetIndex] == 0)
			continue;

		*TargetPriceFields[GroupIndex] = Plan.TargetPrices[TargetIndex];
		if (!UseCommonStop)
			*StopPriceFields[GroupIndex] = Plan.StopPrice;
		*GroupQuantityFields[GroupIndex] = Plan.TargetQuantities[TargetIndex];
		++GroupIndex;
	}

	NewOrder.AttachedOrderTarget1Type = SCT_ORDERTYPE_LIMIT;
	NewOrder.AttachedOrderTarget2Type = SCT_ORDERTYPE_LIMIT;
	NewOrder.AttachedOrderTarget3Type = SCT_ORDERTYPE_LIMIT;
	NewOrder.AttachedOrderTarget4Type = SCT_ORDERTYPE_LIMIT;

	if (UseCommonStop)
	{
		NewOrder.StopAllPrice = Plan.StopPrice;
		NewOrder.AttachedOrderStopAllType = SCT_ORDERTYPE_STOP;
	}
	else
	{
		NewOrder.AttachedOrderStop1Type = SCT_ORDERTYPE_STOP;
		NewOrder.AttachedOrderStop2Type = SCT_ORDERTYPE_STOP;
		NewOrder.AttachedOrderStop3Type = SCT_ORDERTYPE_STOP;
		NewOrder.AttachedOrderStop4Type = SCT_ORDERTYPE_STOP;
	}

	sc.MaximumPositionAllowed = Plan.TotalQuantity + static_cast<int>(fabs(PositionData.PositionQuantity));

	const int Result = static_cast<int>(Direction == DIRECTION_LONG ? sc.BuyEntry(NewOrder) : sc.SellEntry(NewOrder));

	SCString Message;
	if (Result > 0)
	{
		// The stop at entry sets 1R for the position status text.
		sc.GetPersistentDouble(PD_ENTRY_STOP) = Plan.StopPrice;
		sc.GetPersistentInt(PI_ENTRY_DIRECTION) = Direction;
		sc.GetPersistentDouble(PD_ENTRY_TARGET1) = Plan.TargetPrices[0];
		sc.GetPersistentDouble(PD_ENTRY_ONE_R) = (Plan.EntryPrice - Plan.StopPrice) * Direction;

		Message = "Risk Entry: sent ";
		Message += RiskEntry_DescribePlan(sc, Label, Plan, true);
	}
	else
		Message.Format("Risk Entry: %s order error. %s", Label, sc.GetTradingErrorTextMessage(Result));

	sc.AddMessageToLog(Message, Result > 0 ? 0 : 1);

	return Result > 0;
}

/*==========================================================================*/
// Persistent variables for the draggable stop line of one direction.
struct s_StopLineState
{
	int& r_LineNumber;
	int& r_IsManual;
	double& r_LastSetPrice;
};

s_StopLineState RiskEntry_GetStopLineState(SCStudyInterfaceRef sc, int Direction)
{
	if (Direction == DIRECTION_LONG)
		return { sc.GetPersistentInt(PI_LONG_LINE_NUMBER), sc.GetPersistentInt(PI_LONG_LINE_IS_MANUAL), sc.GetPersistentDouble(PD_LONG_LINE_LAST_PRICE) };

	return { sc.GetPersistentInt(PI_SHORT_LINE_NUMBER), sc.GetPersistentInt(PI_SHORT_LINE_IS_MANUAL), sc.GetPersistentDouble(PD_SHORT_LINE_LAST_PRICE) };
}

/*==========================================================================*/
void RiskEntry_DeleteStopLine(SCStudyInterfaceRef sc, int Direction)
{
	s_StopLineState State = RiskEntry_GetStopLineState(sc, Direction);

	if (State.r_LineNumber != 0 && sc.UserDrawnChartDrawingExists(sc.ChartNumber, State.r_LineNumber) > 0)
		sc.DeleteUserDrawnACSDrawing(sc.ChartNumber, State.r_LineNumber);

	State.r_LineNumber = 0;
	State.r_IsManual = 0;
	State.r_LastSetPrice = 0.0;
}

/*==========================================================================*/
// Returns the stop price the user dragged the line to, or 0 if the line is
// still following the swing. A line counts as moved once its price differs
// from the price this study last set it to.
double RiskEntry_ReadStopLine(SCStudyInterfaceRef sc, int Direction)
{
	s_StopLineState State = RiskEntry_GetStopLineState(sc, Direction);

	// The user deleted the line: go back to following the swing.
	if (State.r_LineNumber != 0 && sc.UserDrawnChartDrawingExists(sc.ChartNumber, State.r_LineNumber) == 0)
	{
		State.r_LineNumber = 0;
		State.r_IsManual = 0;
	}

	if (State.r_LineNumber == 0)
		return 0.0;

	s_UseTool Line;
	if (sc.GetUserDrawnDrawingByLineNumber(sc.ChartNumber, State.r_LineNumber, Line) == 0)
		return State.r_IsManual ? State.r_LastSetPrice : 0.0;

	const double LinePrice = sc.RoundToTickSize(static_cast<double>(Line.BeginValue));

	if (fabs(LinePrice - State.r_LastSetPrice) >= sc.TickSize * 0.5)
	{
		State.r_IsManual = 1;
		State.r_LastSetPrice = LinePrice;
	}

	return State.r_IsManual ? State.r_LastSetPrice : 0.0;
}

/*==========================================================================*/
// Draws the line at the plan's stop, or moves it there if it is following the swing.
void RiskEntry_UpdateStopLine(SCStudyInterfaceRef sc, int Direction, const s_RiskEntryPlan& Plan)
{
	SCSubgraphRef Subgraph_LineStyle = (Direction == DIRECTION_LONG) ? sc.Subgraph[0] : sc.Subgraph[1];

	s_StopLineState State = RiskEntry_GetStopLineState(sc, Direction);

	if (State.r_IsManual && State.r_LineNumber != 0)
		return;

	// The line stays while the plan can't be sent (risk too high, stop on the wrong
	// side), so it can be dragged to a stop that works. It only goes when no stop is known.
	if (!Plan.HasStop)
	{
		RiskEntry_DeleteStopLine(sc, Direction);
		return;
	}

	if (State.r_LineNumber != 0 && fabs(Plan.StopPrice - State.r_LastSetPrice) < sc.TickSize * 0.5)
		return;

	s_UseTool Tool;
	Tool.Clear();
	Tool.ChartNumber = sc.ChartNumber;
	Tool.DrawingType = DRAWING_HORIZONTALLINE;
	Tool.Region = sc.GraphRegion;
	Tool.AddMethod = UTAM_ADD_OR_ADJUST;
	Tool.AddAsUserDrawnDrawing = 1;
	// Not saved with the Chartbook: the study recreates the lines when it loads.
	Tool.AllowSaveToChartbook = 0;
	Tool.BeginDateTime = sc.BaseDateTimeIn[sc.ArraySize - 1];
	Tool.BeginValue = static_cast<float>(Plan.StopPrice);
	Tool.EndValue = Tool.BeginValue;
	Tool.Color = Subgraph_LineStyle.PrimaryColor;
	Tool.LineWidth = static_cast<uint16_t>(max(1, static_cast<int>(Subgraph_LineStyle.LineWidth)));
	Tool.LineStyle = Subgraph_LineStyle.LineStyle;
	Tool.DisplayHorizontalLineValue = 1;
	Tool.Text = (Direction == DIRECTION_LONG) ? "Long Stop" : "Short Stop";

	if (State.r_LineNumber != 0)
		Tool.LineNumber = State.r_LineNumber;

	if (sc.UseTool(Tool) > 0)
	{
		State.r_LineNumber = Tool.LineNumber;
		State.r_LastSetPrice = Plan.StopPrice;
	}
}

/*==========================================================================*/
// The working stop of the open position.
struct s_RiskEntryPositionStop
{
	double Price = 0.0;  // nearest working stop, 0 if none
	double Quantity = 0.0;
};

// Finds the working stop order on the exit side of the position for the chart's
// symbol and account. Separate stops at the same price are added together.
s_RiskEntryPositionStop RiskEntry_GetPositionStop(SCStudyInterfaceRef sc, int PositionDirection, double AveragePrice)
{
	s_RiskEntryPositionStop Stop;
	const BuySellEnum ExitSide = (PositionDirection == DIRECTION_LONG) ? BSE_SELL : BSE_BUY;

	s_SCTradeOrder Order;
	for (int OrderIndex = 0; sc.GetOrderByIndex(OrderIndex, Order) != SCTRADING_ORDER_ERROR; ++OrderIndex)
	{
		if (!IsWorkingOrderStatus(Order.OrderStatusCode) || Order.BuySell != ExitSide)
			continue;

		if (Order.OrderTypeAsInt != SCT_ORDERTYPE_STOP && Order.OrderTypeAsInt != SCT_ORDERTYPE_STOP_LIMIT)
			continue;

		const double Quantity = Order.OrderQuantity - Order.FilledQuantity;

		if (Stop.Price == 0.0 || fabs(Order.Price1 - AveragePrice) < fabs(Stop.Price - AveragePrice) - sc.TickSize / 2)
		{
			Stop.Price = Order.Price1;
			Stop.Quantity = Quantity;
		}
		else if (sc.FormattedEvaluateUsingDoubles(Order.Price1, sc.BaseGraphValueFormat, EQUAL_OPERATOR, Stop.Price, sc.BaseGraphValueFormat))
			Stop.Quantity += Quantity;
	}

	return Stop;
}

/*==========================================================================*/
// Add 1: one contract at market on the position's side, paired OCO with its own
// target 0.5R beyond the entry's first target and its own stop at the working
// stop's price. Needs an entry sent by this study, which is where 1R and the
// first target come from. Returns true if the order was accepted.
bool RiskEntry_SubmitAdd(SCStudyInterfaceRef sc, int PositionDirection, const s_SCPositionData& PositionData)
{
	const char* Label = (PositionDirection == DIRECTION_LONG) ? "Add 1 Buy" : "Add 1 Sell";
	SCString Message;

	const double FirstTarget = sc.GetPersistentDouble(PD_ENTRY_TARGET1);
	const double OneR = sc.GetPersistentDouble(PD_ENTRY_ONE_R);

	if (sc.GetPersistentInt(PI_ENTRY_DIRECTION) != PositionDirection || FirstTarget == 0.0 || OneR <= 0.0)
	{
		Message.Format("Risk Entry: %s not sent. The first target isn't known: the position wasn't entered by this study on this chart, or the chart was reopened since.", Label);
		sc.AddMessageToLog(Message, 1);
		return false;
	}

	const s_RiskEntryPositionStop Stop = RiskEntry_GetPositionStop(sc, PositionDirection, PositionData.AveragePrice);

	if (Stop.Price == 0.0)
	{
		Message.Format("Risk Entry: %s not sent. No working stop.", Label);
		sc.AddMessageToLog(Message, 1);
		return false;
	}

	const double TargetPrice = sc.RoundToTickSize(FirstTarget + PositionDirection * 0.5 * OneR);
	double Price = (PositionDirection == DIRECTION_LONG) ? sc.Ask : sc.Bid;
	if (Price == 0.0)
		Price = sc.LastTradePrice;

	if ((Price - Stop.Price) * PositionDirection <= 0.0 || (TargetPrice - Price) * PositionDirection <= 0.0)
	{
		Message.Format("Risk Entry: %s not sent. Price %s is not between the stop %s and the add's target %s."
			, Label
			, sc.FormatGraphValue(Price, sc.BaseGraphValueFormat).GetChars()
			, sc.FormatGraphValue(Stop.Price, sc.BaseGraphValueFormat).GetChars()
			, sc.FormatGraphValue(TargetPrice, sc.BaseGraphValueFormat).GetChars());
		sc.AddMessageToLog(Message, 1);
		return false;
	}

	s_SCNewOrder NewOrder;
	NewOrder.OrderQuantity = 1;
	NewOrder.OrderType = SCT_ORDERTYPE_MARKET;
	NewOrder.TimeInForce = SCT_TIF_GOOD_TILL_CANCELED;
	NewOrder.TextTag = "Risk Entry Add";
	NewOrder.Target1Price = TargetPrice;
	NewOrder.Stop1Price = Stop.Price;
	NewOrder.AttachedOrderTarget1Type = SCT_ORDERTYPE_LIMIT;
	NewOrder.AttachedOrderStop1Type = SCT_ORDERTYPE_STOP;

	// Adding to a position needs these whatever Allow Entry When Position or Orders Exist says.
	sc.AllowMultipleEntriesInSameDirection = true;
	sc.AllowEntryWithWorkingOrders = true;
	sc.MaximumPositionAllowed = static_cast<int>(fabs(PositionData.PositionQuantity)) + 1;

	const int Result = static_cast<int>(PositionDirection == DIRECTION_LONG ? sc.BuyEntry(NewOrder) : sc.SellEntry(NewOrder));

	if (Result > 0)
		Message.Format("Risk Entry: sent %s: 1 @ ~%s  Stop %s  Target %s"
			, Label
			, sc.FormatGraphValue(Price, sc.BaseGraphValueFormat).GetChars()
			, sc.FormatGraphValue(Stop.Price, sc.BaseGraphValueFormat).GetChars()
			, sc.FormatGraphValue(TargetPrice, sc.BaseGraphValueFormat).GetChars());
	else
		Message.Format("Risk Entry: %s order error. %s", Label, sc.GetTradingErrorTextMessage(Result));

	sc.AddMessageToLog(Message, Result > 0 ? 0 : 1);
	return Result > 0;
}

/*==========================================================================*/
// Status text for an open position: side, size, average price, stop and open P/L,
// with the stop and P/L also given as R multiples of the entry risk.
SCString RiskEntry_DescribePosition(SCStudyInterfaceRef sc, const s_SCPositionData& PositionData, int PositionDirection, const s_RiskEntryPositionStop& Stop, double OneRDistance)
{
	const double Quantity = fabs(PositionData.PositionQuantity);
	const double AveragePrice = PositionData.AveragePrice;

	SCString Text;
	Text.Format("Position: %s %g @ %s\n"
		, PositionDirection == DIRECTION_LONG ? "LONG" : "SHORT"
		, Quantity
		, sc.FormatGraphValue(AveragePrice, sc.BaseGraphValueFormat).GetChars());

	SCString Line;

	if (Stop.Price != 0.0)
	{
		const double StopDistance = (AveragePrice - Stop.Price) * PositionDirection;
		const double RiskNow = StopDistance / sc.TickSize * sc.CurrencyValuePerTick * Stop.Quantity;

		Line.Format("Stop %s x%g  Risk $%.2f"
			, sc.FormatGraphValue(Stop.Price, sc.BaseGraphValueFormat).GetChars()
			, Stop.Quantity
			, RiskNow);
		Text += Line;

		if (OneRDistance > 0.0)
		{
			Line.Format(" (%.1fR)", -StopDistance / OneRDistance);
			Text += Line;
		}
	}
	else
		Text += "No working stop";

	Line.Format("\nOpen P/L $%.2f", PositionData.OpenProfitLoss);
	Text += Line;

	if (OneRDistance > 0.0 && Quantity > 0.0)
	{
		const double OneRDollars = OneRDistance / sc.TickSize * sc.CurrencyValuePerTick * Quantity;
		Line.Format(" (%+.2fR)", PositionData.OpenProfitLoss / OneRDollars);
		Text += Line;
	}

	return Text;
}

/*==========================================================================*/
// Hotkeys. Each key input is a list: Off, A to Z, F1 to F12.
const char* const RISKENTRY_KEY_LIST = "Off;A;B;C;D;E;F;G;H;I;J;K;L;M;N;O;P;Q;R;S;T;U;V;W;X;Y;Z;F1;F2;F3;F4;F5;F6;F7;F8;F9;F10;F11;F12";

// List index of a letter, for the defaults.
int RiskEntry_KeyIndex(char Letter)
{
	return Letter - 'A' + 1;
}

// Windows virtual key code for a key list index, or 0 for Off.
int RiskEntry_KeyCode(int ListIndex)
{
	if (ListIndex >= 1 && ListIndex <= 26)
		return 'A' + ListIndex - 1;

	if (ListIndex >= 27 && ListIndex <= 38)
		return 0x70 + ListIndex - 27;  // VK_F1 to VK_F12

	return 0;
}

enum HotkeyModifierEnum : int
{
	// Same order as the Hotkey Modifier list.
	MODIFIER_CTRL = 0,
	MODIFIER_SHIFT = 1,
	MODIFIER_ALT = 2,
	MODIFIER_CTRL_SHIFT = 3,
	MODIFIER_CTRL_ALT = 4,
	MODIFIER_ALT_SHIFT = 5,
	MODIFIER_NONE = 6,
};

// Whether a modifier key is down. Sierra sends Ctrl and Shift as key events of their own
// and reports them as up on the letter's event, so Windows is asked for the key state of
// the keystroke being handled (GetKeyState, not the live keyboard).
bool RiskEntry_IsKeyDown(int VirtualKey)
{
	return (GetKeyState(VirtualKey) & 0x8000) != 0;
}

// True if exactly the chosen modifier keys are held.
bool RiskEntry_ModifierMatches(SCStudyInterfaceRef sc, int Modifier)
{
	const bool Ctrl = sc.IsKeyPressed_Control != 0 || RiskEntry_IsKeyDown(VK_CONTROL);
	const bool Shift = sc.IsKeyPressed_Shift != 0 || RiskEntry_IsKeyDown(VK_SHIFT);
	const bool Alt = sc.IsKeyPressed_Alt != 0 || RiskEntry_IsKeyDown(VK_MENU);

	switch (Modifier)
	{
	case MODIFIER_CTRL_SHIFT: return Ctrl && Shift && !Alt;
	case MODIFIER_CTRL_ALT: return Ctrl && Alt && !Shift;
	case MODIFIER_ALT_SHIFT: return Alt && Shift && !Ctrl;
	case MODIFIER_CTRL: return Ctrl && !Shift && !Alt;
	case MODIFIER_SHIFT: return Shift && !Ctrl && !Alt;
	case MODIFIER_ALT: return Alt && !Ctrl && !Shift;
	default: return !Ctrl && !Shift && !Alt;
	}
}

/*==========================================================================*/
SCSFExport scsf_RiskEntry(SCStudyInterfaceRef sc)
{
	SCSubgraphRef Subgraph_LongStop = sc.Subgraph[0];
	SCSubgraphRef Subgraph_ShortStop = sc.Subgraph[1];
	SCSubgraphRef Subgraph_StatusText = sc.Subgraph[2];

	SCInputRef Input_Enabled = sc.Input[INPUT_ENABLED];
	SCInputRef Input_RiskAmount = sc.Input[INPUT_RISK_AMOUNT];
	SCInputRef Input_CommissionPerContract = sc.Input[INPUT_COMMISSION];
	SCInputRef Input_SwingStrength = sc.Input[INPUT_SWING_STRENGTH];
	SCInputRef Input_MaxBarsBack = sc.Input[INPUT_MAX_BARS_BACK];
	SCInputRef Input_StopOffsetInTicks = sc.Input[INPUT_STOP_OFFSET];
	SCInputRef Input_MinimumStopDistanceInTicks = sc.Input[INPUT_MIN_SWING_DISTANCE];
	SCInputRef Input_MaximumQuantity = sc.Input[INPUT_MAX_QUANTITY];
	SCInputRef Input_Target1RMultiple = sc.Input[INPUT_TARGET1_R];
	SCInputRef Input_Target2RMultiple = sc.Input[INPUT_TARGET2_R];
	SCInputRef Input_Target3RMultiple = sc.Input[INPUT_TARGET3_R];
	SCInputRef Input_Target1Percent = sc.Input[INPUT_TARGET1_PERCENT];
	SCInputRef Input_Target2Percent = sc.Input[INPUT_TARGET2_PERCENT];
	SCInputRef Input_AllowEntryWithPosition = sc.Input[INPUT_ALLOW_ENTRY_WITH_POSITION];
	SCInputRef Input_TextHorizontalPosition = sc.Input[INPUT_TEXT_HORIZONTAL];
	SCInputRef Input_TextVerticalPosition = sc.Input[INPUT_TEXT_VERTICAL];
	SCInputRef Input_NumberOfBarsForLines = sc.Input[INPUT_FIXED_LINE_BARS];
	SCInputRef Input_UseDraggableStopLines = sc.Input[INPUT_DRAGGABLE_LINES];
	SCInputRef Input_ResetStopLinesAfterEntry = sc.Input[INPUT_RESET_AFTER_ENTRY];
	SCInputRef Input_Target4RMultiple = sc.Input[INPUT_TARGET4_R];
	SCInputRef Input_Target3Percent = sc.Input[INPUT_TARGET3_PERCENT];
	SCInputRef Input_UseCommonStop = sc.Input[INPUT_COMMON_STOP];
	SCInputRef Input_TextOnRightSide = sc.Input[INPUT_TEXT_RIGHT_SIDE];
	SCInputRef Input_UseFallbackStop = sc.Input[INPUT_FALLBACK_STOP];
	SCInputRef Input_FallbackLookback = sc.Input[INPUT_FALLBACK_BARS];
	SCInputRef Input_HotkeyModifier = sc.Input[INPUT_HOTKEY_MODIFIER];
	SCInputRef Input_KeyToggle = sc.Input[INPUT_KEY_TOGGLE];
	SCInputRef Input_KeyExecute = sc.Input[INPUT_KEY_EXECUTE];
	SCInputRef Input_KeyHalfSize = sc.Input[INPUT_KEY_HALF_SIZE];
	SCInputRef Input_KeyAdd = sc.Input[INPUT_KEY_ADD];
	SCInputRef Input_KeyReset = sc.Input[INPUT_KEY_RESET];

	if (sc.SetDefaults)
	{
		sc.GraphName = "Risk Entry";
		sc.StudyDescription = "Market entry sized to a dollar risk, with the stop beyond the previous swing and up to 4 OCO limit targets. Hotkeys (set in the inputs) change direction, execute, execute at half size, add 1 contract and reset the stop line, on the chart that has focus.";

		sc.AutoLoop = 0;
		sc.GraphRegion = 0;
		sc.CalculationPrecedence = LOW_PREC_LEVEL;
		sc.UpdateAlways = 1;

		Subgraph_LongStop.Name = "Long Stop (Swing Low)";
		Subgraph_LongStop.DrawStyle = DRAWSTYLE_LINE;
		Subgraph_LongStop.PrimaryColor = RGB(255, 80, 80);
		Subgraph_LongStop.LineStyle = LINESTYLE_DASH;
		Subgraph_LongStop.LineLabel = LL_DISPLAY_VALUE | LL_VALUE_ALIGN_VALUES_SCALE | LL_VALUE_ALIGN_CENTER | LL_DISPLAY_NAME | LL_NAME_ALIGN_LEFT_EDGE | LL_NAME_ALIGN_BELOW;
		Subgraph_LongStop.DrawZeros = false;
		Subgraph_LongStop.DisplayNameValueInWindowsFlags = 0;
		Subgraph_LongStop.DisplayNameValueInDataLine = 0;

		Subgraph_ShortStop.Name = "Short Stop (Swing High)";
		Subgraph_ShortStop.DrawStyle = DRAWSTYLE_LINE;
		Subgraph_ShortStop.PrimaryColor = RGB(255, 160, 0);
		Subgraph_ShortStop.LineStyle = LINESTYLE_DASH;
		Subgraph_ShortStop.LineLabel = LL_DISPLAY_VALUE | LL_VALUE_ALIGN_VALUES_SCALE | LL_VALUE_ALIGN_CENTER | LL_DISPLAY_NAME | LL_NAME_ALIGN_LEFT_EDGE | LL_NAME_ALIGN_ABOVE;
		Subgraph_ShortStop.DrawZeros = false;
		Subgraph_ShortStop.DisplayNameValueInWindowsFlags = 0;
		Subgraph_ShortStop.DisplayNameValueInDataLine = 0;

		Subgraph_StatusText.Name = "Status Text";
		Subgraph_StatusText.DrawStyle = DRAWSTYLE_CUSTOM_TEXT;
		Subgraph_StatusText.PrimaryColor = RGB(170, 186, 208);  // soft blue-gray, close to the price scale text on a dark chart
		Subgraph_StatusText.LineWidth = 10;
		Subgraph_StatusText.DisplayNameValueInWindowsFlags = 0;
		Subgraph_StatusText.DisplayNameValueInDataLine = 0;

		Input_Enabled.Name = "Enabled";
		Input_Enabled.SetYesNo(true);

		Input_RiskAmount.Name = "Risk Amount ($)";
		Input_RiskAmount.SetFloat(350.0f);
		Input_RiskAmount.SetFloatLimits(0.01f, FLT_MAX);

		Input_CommissionPerContract.Name = "Commission per Contract, Round Trip ($)";
		Input_CommissionPerContract.SetFloat(0.0f);
		Input_CommissionPerContract.SetFloatLimits(0.0f, FLT_MAX);

		Input_SwingStrength.Name = "Swing Strength (Bars Each Side)";
		Input_SwingStrength.SetInt(3);
		Input_SwingStrength.SetIntLimits(1, 50);

		Input_MaxBarsBack.Name = "Maximum Bars to Search Back for Swing";
		Input_MaxBarsBack.SetInt(100);
		Input_MaxBarsBack.SetIntLimits(5, 5000);

		Input_StopOffsetInTicks.Name = "Stop Offset Beyond Swing (Ticks)";
		Input_StopOffsetInTicks.SetInt(1);
		Input_StopOffsetInTicks.SetIntLimits(0, 1000);

		Input_MinimumStopDistanceInTicks.Name = "Minimum Swing Distance From Price (Ticks)";
		Input_MinimumStopDistanceInTicks.SetInt(2);
		Input_MinimumStopDistanceInTicks.SetIntLimits(0, 1000);

		Input_MaximumQuantity.Name = "Maximum Quantity";
		Input_MaximumQuantity.SetInt(10);
		Input_MaximumQuantity.SetIntLimits(1, 1000000);

		Input_Target1RMultiple.Name = "Target 1 (R Multiple)";
		Input_Target1RMultiple.SetFloat(2.0f);
		Input_Target1RMultiple.SetFloatLimits(0.1f, 100.0f);

		Input_Target2RMultiple.Name = "Target 2 (R Multiple)";
		Input_Target2RMultiple.SetFloat(4.0f);
		Input_Target2RMultiple.SetFloatLimits(0.1f, 100.0f);

		Input_Target3RMultiple.Name = "Target 3 (R Multiple)";
		Input_Target3RMultiple.SetFloat(6.0f);
		Input_Target3RMultiple.SetFloatLimits(0.1f, 100.0f);

		Input_Target4RMultiple.Name = "Target 4 (R Multiple)";
		Input_Target4RMultiple.SetFloat(8.0f);
		Input_Target4RMultiple.SetFloatLimits(0.1f, 100.0f);

		Input_Target1Percent.Name = "Target 1 % of Quantity";
		Input_Target1Percent.SetInt(25);
		Input_Target1Percent.SetIntLimits(0, 100);

		Input_Target2Percent.Name = "Target 2 % of Quantity";
		Input_Target2Percent.SetInt(25);
		Input_Target2Percent.SetIntLimits(0, 100);

		Input_Target3Percent.Name = "Target 3 % of Quantity (Target 4 gets the rest)";
		Input_Target3Percent.SetInt(25);
		Input_Target3Percent.SetIntLimits(0, 100);

		Input_UseCommonStop.Name = "Use One Common Stop for All Contracts";
		Input_UseCommonStop.SetYesNo(true);

		Input_AllowEntryWithPosition.Name = "Allow Entry When Position or Orders Exist";
		Input_AllowEntryWithPosition.SetYesNo(false);

		Input_TextHorizontalPosition.Name.Format("Text - Horizontal Position From Edge (1-%d)", static_cast<int>(CHART_DRAWING_MAX_HORIZONTAL_AXIS_RELATIVE_POSITION));
		Input_TextHorizontalPosition.SetInt(5);
		Input_TextHorizontalPosition.SetIntLimits(1, static_cast<int>(CHART_DRAWING_MAX_HORIZONTAL_AXIS_RELATIVE_POSITION));

		Input_TextVerticalPosition.Name.Format("Text - Vertical Position From Bottom (1-%d)", static_cast<int>(CHART_DRAWING_MAX_VERTICAL_AXIS_RELATIVE_POSITION));
		Input_TextVerticalPosition.SetInt(95);
		Input_TextVerticalPosition.SetIntLimits(1, static_cast<int>(CHART_DRAWING_MAX_VERTICAL_AXIS_RELATIVE_POSITION));

		Input_NumberOfBarsForLines.Name = "Number of Bars to Draw Stop Lines (Fixed Lines Only)";
		Input_NumberOfBarsForLines.SetInt(20);
		Input_NumberOfBarsForLines.SetIntLimits(1, 1000);

		Input_UseDraggableStopLines.Name = "Use Draggable Stop Lines";
		Input_UseDraggableStopLines.SetYesNo(true);

		Input_ResetStopLinesAfterEntry.Name = "Reset Stop Line to Swing After Entry";
		Input_ResetStopLinesAfterEntry.SetYesNo(true);

		Input_UseFallbackStop.Name = "If No Swing Found, Use Lowest Low / Highest High";
		Input_UseFallbackStop.SetYesNo(true);

		Input_FallbackLookback.Name = "Bars for Lowest Low / Highest High";
		Input_FallbackLookback.SetInt(20);
		Input_FallbackLookback.SetIntLimits(1, 5000);

		Input_TextOnRightSide.Name = "Text - Show on Right Side";
		Input_TextOnRightSide.SetYesNo(true);

		Input_HotkeyModifier.Name = "Hotkey Modifier";
		Input_HotkeyModifier.SetCustomInputStrings("Ctrl;Shift;Alt;Ctrl+Shift;Ctrl+Alt;Alt+Shift;None");
		Input_HotkeyModifier.SetCustomInputIndex(MODIFIER_CTRL_SHIFT);

		Input_KeyToggle.Name = "Key: Change Direction";
		Input_KeyToggle.SetCustomInputStrings(RISKENTRY_KEY_LIST);
		Input_KeyToggle.SetCustomInputIndex(RiskEntry_KeyIndex('J'));

		Input_KeyExecute.Name = "Key: Execute";
		Input_KeyExecute.SetCustomInputStrings(RISKENTRY_KEY_LIST);
		Input_KeyExecute.SetCustomInputIndex(RiskEntry_KeyIndex('E'));

		Input_KeyHalfSize.Name = "Key: Execute 0.5X";
		Input_KeyHalfSize.SetCustomInputStrings(RISKENTRY_KEY_LIST);
		Input_KeyHalfSize.SetCustomInputIndex(RiskEntry_KeyIndex('X'));

		Input_KeyAdd.Name = "Key: Add 1 (in a position)";
		Input_KeyAdd.SetCustomInputStrings(RISKENTRY_KEY_LIST);
		Input_KeyAdd.SetCustomInputIndex(RiskEntry_KeyIndex('K'));

		Input_KeyReset.Name = "Key: Default Stop (reset the stop line to the swing)";
		Input_KeyReset.SetCustomInputStrings(RISKENTRY_KEY_LIST);
		Input_KeyReset.SetCustomInputIndex(RiskEntry_KeyIndex('R'));

		// Section headings. Sierra has no separator input, so each heading is a list input with one blank choice.
		SCInputRef Input_HeadingGeneral = sc.Input[INPUT_HEADING_GENERAL];
		SCInputRef Input_HeadingRisk = sc.Input[INPUT_HEADING_RISK];
		SCInputRef Input_HeadingStop = sc.Input[INPUT_HEADING_STOP];
		SCInputRef Input_HeadingTargets = sc.Input[INPUT_HEADING_TARGETS];
		SCInputRef Input_HeadingHotkeys = sc.Input[INPUT_HEADING_HOTKEYS];
		SCInputRef Input_HeadingDisplay = sc.Input[INPUT_HEADING_DISPLAY];

		Input_HeadingGeneral.Name = "===== General =====";
		Input_HeadingRisk.Name = "===== Risk and Size =====";
		Input_HeadingStop.Name = "===== Stop =====";
		Input_HeadingTargets.Name = "===== Targets =====";
		Input_HeadingHotkeys.Name = "===== Hotkeys =====";
		Input_HeadingDisplay.Name = "===== Display =====";

		for (int Index = INPUT_HEADING_GENERAL; Index <= INPUT_HEADING_DISPLAY; ++Index)
		{
			sc.Input[Index].SetCustomInputStrings(" ");
			sc.Input[Index].SetCustomInputIndex(0);
		}

		// Input numbers stay fixed so saved settings carry over; DisplayOrder sets the order shown.
		int DisplayOrder = 1;

		Input_HeadingGeneral.DisplayOrder = DisplayOrder++;
		Input_Enabled.DisplayOrder = DisplayOrder++;
		Input_AllowEntryWithPosition.DisplayOrder = DisplayOrder++;

		Input_HeadingRisk.DisplayOrder = DisplayOrder++;
		Input_RiskAmount.DisplayOrder = DisplayOrder++;
		Input_CommissionPerContract.DisplayOrder = DisplayOrder++;
		Input_MaximumQuantity.DisplayOrder = DisplayOrder++;

		Input_HeadingStop.DisplayOrder = DisplayOrder++;
		Input_SwingStrength.DisplayOrder = DisplayOrder++;
		Input_MaxBarsBack.DisplayOrder = DisplayOrder++;
		Input_MinimumStopDistanceInTicks.DisplayOrder = DisplayOrder++;
		Input_StopOffsetInTicks.DisplayOrder = DisplayOrder++;
		Input_UseFallbackStop.DisplayOrder = DisplayOrder++;
		Input_FallbackLookback.DisplayOrder = DisplayOrder++;
		Input_UseCommonStop.DisplayOrder = DisplayOrder++;
		Input_UseDraggableStopLines.DisplayOrder = DisplayOrder++;
		Input_ResetStopLinesAfterEntry.DisplayOrder = DisplayOrder++;

		Input_HeadingTargets.DisplayOrder = DisplayOrder++;
		Input_Target1RMultiple.DisplayOrder = DisplayOrder++;
		Input_Target2RMultiple.DisplayOrder = DisplayOrder++;
		Input_Target3RMultiple.DisplayOrder = DisplayOrder++;
		Input_Target4RMultiple.DisplayOrder = DisplayOrder++;
		Input_Target1Percent.DisplayOrder = DisplayOrder++;
		Input_Target2Percent.DisplayOrder = DisplayOrder++;
		Input_Target3Percent.DisplayOrder = DisplayOrder++;

		Input_HeadingHotkeys.DisplayOrder = DisplayOrder++;
		Input_HotkeyModifier.DisplayOrder = DisplayOrder++;
		Input_KeyToggle.DisplayOrder = DisplayOrder++;
		Input_KeyExecute.DisplayOrder = DisplayOrder++;
		Input_KeyHalfSize.DisplayOrder = DisplayOrder++;
		Input_KeyAdd.DisplayOrder = DisplayOrder++;
		Input_KeyReset.DisplayOrder = DisplayOrder++;

		Input_HeadingDisplay.DisplayOrder = DisplayOrder++;
		Input_TextOnRightSide.DisplayOrder = DisplayOrder++;
		Input_TextHorizontalPosition.DisplayOrder = DisplayOrder++;
		Input_TextVerticalPosition.DisplayOrder = DisplayOrder++;
		Input_NumberOfBarsForLines.DisplayOrder = DisplayOrder++;

		// Attached orders are defined on the order itself, so the Trade Window's are not used.
		sc.SupportAttachedOrdersForTrading = false;
		sc.UseGUIAttachedOrderSetting = false;
		sc.AllowMultipleEntriesInSameDirection = false;
		sc.SupportReversals = false;
		sc.AllowOppositeEntryWithOpposingPositionOrOrders = false;
		sc.CancelAllOrdersOnEntriesAndReversals = false;
		sc.AllowEntryWithWorkingOrders = false;
		sc.CancelAllWorkingOrdersOnExit = false;
		sc.AllowOnlyOneTradePerBar = false;
		sc.MaintainTradeStatisticsAndTradesData = true;
		sc.SendOrdersToTradeService = false;
		sc.ReceiveKeyboardKeyEvents = 1;
		sc.SupportKeyboardModifierStates = 1;  // without this, Ctrl / Shift / Alt always read as up

		return;
	}

	const bool UseDraggableStopLines = Input_UseDraggableStopLines.GetYesNo();

	// Remove the stop lines when the study is removed, hidden or switched to fixed lines,
	// and the status text when it is removed or hidden.
	if (sc.LastCallToFunction || sc.HideStudy || !UseDraggableStopLines)
	{
		RiskEntry_DeleteStopLine(sc, DIRECTION_LONG);
		RiskEntry_DeleteStopLine(sc, DIRECTION_SHORT);
	}

	if (sc.LastCallToFunction || sc.HideStudy)
		RiskEntry_DeleteStatusText(sc);

	if (sc.LastCallToFunction)
		return;

	// Set here too so a study added before the hotkeys existed starts receiving keys.
	sc.ReceiveKeyboardKeyEvents = 1;
	sc.SupportKeyboardModifierStates = 1;

	// Selected side. Persistent variables start at 0 when the study or Chartbook loads, which means Long.
	int& r_SelectedDirection = sc.GetPersistentInt(PI_SELECTED_DIRECTION);
	if (r_SelectedDirection != DIRECTION_SHORT)
		r_SelectedDirection = DIRECTION_LONG;

	bool DirectionChanged = false;

	if (sc.IsFullRecalculation)
	{
		// The stop lines carry their own price labels, so keep the subgraph values out of the
		// Region Data Line and Values windows. Set here too so a study already on a chart picks it up.
		Subgraph_LongStop.DisplayNameValueInWindowsFlags = 0;
		Subgraph_LongStop.DisplayNameValueInDataLine = 0;
		Subgraph_ShortStop.DisplayNameValueInWindowsFlags = 0;
		Subgraph_ShortStop.DisplayNameValueInDataLine = 0;
	}

	// These follow the inputs so a change in Allow Entry takes effect without re-adding the study.
	sc.AllowEntryWithWorkingOrders = Input_AllowEntryWithPosition.GetYesNo();
	sc.AllowMultipleEntriesInSameDirection = Input_AllowEntryWithPosition.GetYesNo();
	sc.SendOrdersToTradeService = !sc.GlobalTradeSimulationIsOn;

	// Hotkeys. Sierra sends key events only to the chart that has focus.
	bool ExecuteRequested = false;
	int StopMultiplier = 1;  // 2 for Execute 0.5X
	bool AddRequested = false;
	bool ResetStopLine = false;

	const int KeyCode = sc.KeyboardKeyEventCode;

	const bool IsHotkey = KeyCode != 0 && !sc.IsFullRecalculation && RiskEntry_ModifierMatches(sc, Input_HotkeyModifier.GetIndex())
		&& (KeyCode == RiskEntry_KeyCode(Input_KeyToggle.GetIndex())
			|| KeyCode == RiskEntry_KeyCode(Input_KeyExecute.GetIndex())
			|| KeyCode == RiskEntry_KeyCode(Input_KeyHalfSize.GetIndex())
			|| KeyCode == RiskEntry_KeyCode(Input_KeyAdd.GetIndex())
			|| KeyCode == RiskEntry_KeyCode(Input_KeyReset.GetIndex()));

	// Hiding the study turns its hotkeys off. A press says so in the Message Log,
	// once a second at most, so a held key doesn't fill it.
	if (IsHotkey && sc.HideStudy)
	{
		double& r_LastIgnoredLogTime = sc.GetPersistentDouble(PD_LAST_IGNORED_LOG_TIME);
		const double Now = sc.CurrentSystemDateTimeMS.GetAsDouble();
		if (Now - r_LastIgnoredLogTime >= 1.0 / SECONDS_PER_DAY)
		{
			sc.AddMessageToLog("Risk Entry: hotkey ignored, the study is hidden. Show it to use the hotkeys.", 0);
			r_LastIgnoredLogTime = Now;
		}
	}
	else if (IsHotkey)
	{
		if (KeyCode == RiskEntry_KeyCode(Input_KeyToggle.GetIndex()))
		{
			r_SelectedDirection = -r_SelectedDirection;
			DirectionChanged = true;
		}
		else if (KeyCode == RiskEntry_KeyCode(Input_KeyExecute.GetIndex()))
			ExecuteRequested = true;
		else if (KeyCode == RiskEntry_KeyCode(Input_KeyHalfSize.GetIndex()))
		{
			ExecuteRequested = true;
			StopMultiplier = 2;
		}
		else if (KeyCode == RiskEntry_KeyCode(Input_KeyAdd.GetIndex()))
			AddRequested = true;
		else if (UseDraggableStopLines && KeyCode == RiskEntry_KeyCode(Input_KeyReset.GetIndex()))
			ResetStopLine = true;
	}

	// A held key repeats. Order keys within 1 second of the last one are ignored, so
	// holding Execute down a moment too long can't send a second order.
	if (ExecuteRequested || AddRequested)
	{
		double& r_LastOrderKeyTime = sc.GetPersistentDouble(PD_LAST_ORDER_KEY_TIME);
		const double Now = sc.CurrentSystemDateTimeMS.GetAsDouble();

		if (Now - r_LastOrderKeyTime < 1.0 / SECONDS_PER_DAY)
		{
			double& r_LastIgnoredLogTime = sc.GetPersistentDouble(PD_LAST_IGNORED_LOG_TIME);
			if (Now - r_LastIgnoredLogTime >= 1.0 / SECONDS_PER_DAY)
			{
				sc.AddMessageToLog("Risk Entry: order hotkey ignored, less than 1 second after the last one.", 0);
				r_LastIgnoredLogTime = Now;
			}

			ExecuteRequested = false;
			AddRequested = false;
		}
		else
			r_LastOrderKeyTime = Now;
	}

	const int Direction = r_SelectedDirection;
	const int OtherDirection = -Direction;
	const bool IsLong = Direction == DIRECTION_LONG;

	// Open position on the chart's symbol and account.
	s_SCPositionData PositionData;
	sc.GetTradePosition(PositionData);

	const int PositionDirection = PositionData.PositionQuantity > 0 ? DIRECTION_LONG : (PositionData.PositionQuantity < 0 ? DIRECTION_SHORT : 0);
	const bool InPosition = PositionDirection != 0;

	// The entry stop is kept until the position goes flat, then forgotten.
	int& r_WasInPosition = sc.GetPersistentInt(PI_WAS_IN_POSITION);
	const bool PositionStateChanged = (r_WasInPosition != 0) != InPosition;

	// Also forgotten when flat with no working orders, so an entry that was rejected or
	// cancelled doesn't set 1R for a later trade entered some other way.
	if (!InPosition && (r_WasInPosition || !PositionData.WorkingOrdersExist))
	{
		sc.GetPersistentDouble(PD_ENTRY_STOP) = 0.0;
		sc.GetPersistentInt(PI_ENTRY_DIRECTION) = 0;
		sc.GetPersistentDouble(PD_ENTRY_TARGET1) = 0.0;
		sc.GetPersistentDouble(PD_ENTRY_ONE_R) = 0.0;
	}

	r_WasInPosition = InPosition;

	// Only the selected side's stop line is shown, and none while in a position.
	RiskEntry_DeleteStopLine(sc, OtherDirection);

	if (InPosition)
		RiskEntry_DeleteStopLine(sc, Direction);

	if (sc.ArraySize == 0)
		return;

	// Read where the user has dragged the stop line (0 = following the swing).
	double ManualStop = UseDraggableStopLines ? RiskEntry_ReadStopLine(sc, Direction) : 0.0;

	if (AddRequested)
	{
		if (!Input_Enabled.GetYesNo())
			sc.AddMessageToLog("Risk Entry: study is not enabled.", 1);
		else if (!InPosition)
			sc.AddMessageToLog("Risk Entry: Add 1 needs an open position.", 1);
		else
			RiskEntry_SubmitAdd(sc, PositionDirection, PositionData);
	}

	// Execute uses the stop the line is showing, so a pivot that confirms at the
	// moment of the press can't move the stop (and the size) away from what you saw.
	double ExecuteStop = ManualStop;
	if (ExecuteRequested && UseDraggableStopLines && ExecuteStop == 0.0)
	{
		const s_StopLineState LineState = RiskEntry_GetStopLineState(sc, Direction);
		if (LineState.r_LineNumber != 0)
			ExecuteStop = LineState.r_LastSetPrice;
	}

	if (ExecuteRequested)
	{
		if (!Input_Enabled.GetYesNo())
			sc.AddMessageToLog("Risk Entry: study is not enabled.", 1);
		else if (RiskEntry_SubmitEntry(sc, Direction, ExecuteStop, ManualStop != 0.0, StopMultiplier))
			ResetStopLine = UseDraggableStopLines && Input_ResetStopLinesAfterEntry.GetYesNo();
	}

	if (ResetStopLine)
	{
		RiskEntry_GetStopLineState(sc, Direction).r_IsManual = 0;
		ManualStop = 0.0;
	}

	// Live preview: stop line and the size Execute would send. Not needed while in a position.
	const s_RiskEntryPlan Plan = InPosition ? s_RiskEntryPlan() : RiskEntry_BuildPlan(sc, Direction, ManualStop, true);

	if (UseDraggableStopLines && !sc.HideStudy && !InPosition)
		RiskEntry_UpdateStopLine(sc, Direction, Plan);

	// Fixed subgraph lines are only drawn when draggable lines are turned off.
	SCSubgraphRef Subgraph_SelectedStop = IsLong ? Subgraph_LongStop : Subgraph_ShortStop;
	SCSubgraphRef Subgraph_OtherStop = IsLong ? Subgraph_ShortStop : Subgraph_LongStop;

	const int FirstLineIndex = max(0, sc.ArraySize - Input_NumberOfBarsForLines.GetInt());

	// A toggle can leave the other side's line drawn anywhere in the range, so clear the whole range then.
	const int ClearFromIndex = (DirectionChanged || PositionStateChanged || sc.IsFullRecalculation) ? FirstLineIndex : max(0, min(sc.UpdateStartIndex, FirstLineIndex) - 1);

	for (int BarIndex = ClearFromIndex; BarIndex < sc.ArraySize; ++BarIndex)
	{
		const bool IsInLineRange = !UseDraggableStopLines && !InPosition && BarIndex >= FirstLineIndex;
		Subgraph_SelectedStop[BarIndex] = (IsInLineRange && Plan.HasStop) ? static_cast<float>(Plan.StopPrice) : 0.0f;
		Subgraph_OtherStop[BarIndex] = 0.0f;
	}

	SCString StatusText;

	if (InPosition)
	{
		const s_RiskEntryPositionStop Stop = RiskEntry_GetPositionStop(sc, PositionDirection, PositionData.AveragePrice);

		// 1R is the distance from the average fill price to the stop sent with the entry.
		// If that is not known (the chart was reopened, or the entry came from elsewhere),
		// the current working stop is used instead.
		double OneRDistance = 0.0;
		const double EntryStop = sc.GetPersistentDouble(PD_ENTRY_STOP);

		if (EntryStop != 0.0 && sc.GetPersistentInt(PI_ENTRY_DIRECTION) == PositionDirection)
			OneRDistance = (PositionData.AveragePrice - EntryStop) * PositionDirection;

		if (OneRDistance <= 0.0 && Stop.Price != 0.0)
			OneRDistance = (PositionData.AveragePrice - Stop.Price) * PositionDirection;

		if (OneRDistance <= 0.0)
			OneRDistance = 0.0;

		StatusText = RiskEntry_DescribePosition(sc, PositionData, PositionDirection, Stop, OneRDistance);
	}
	else
	{
		StatusText = IsLong ? "Mode: LONG\n" : "Mode: SHORT\n";
		StatusText += RiskEntry_DescribePlan(sc, IsLong ? "Buy" : "Sell", Plan, false);

		if (!Input_Enabled.GetYesNo())
			StatusText += "\nDisabled";
		else if (sc.GlobalTradeSimulationIsOn)
			StatusText += "\nSimulation mode";
		else
			StatusText += "\nLIVE";
	}

	if (!sc.HideStudy)
		RiskEntry_DrawStatusText(sc, StatusText);
}
}  // namespace mmt_RiskEntry

// ==========================================================================
// VWAPExtensions: VWAP Extensions
// ==========================================================================
namespace mmt_VWAPExtensions {
// ----- MishMashTraderVWAPExtensions.cpp
// Copyright (c) 2026 MishMashTrader
// Licensed under the MIT License. See the LICENSE file or https://opensource.org/licenses/MIT
//
// VWAP Extensions: draws the previous period's VWAP and bands across the
// current period, and the current period's open, for Sierra Chart's built-in
// Volume Weighted Average Price study.
//
// At the first bar of each VWAP period, each extension line takes the value
// the VWAP study had on the last bar of the period before, and holds it until
// the next period starts. The first period on the chart has nothing to extend.
//
// Values are copied from the VWAP study's subgraphs, so they match it exactly
// (including Base On Underlying Data). Periods come from the VWAP study's own
// Time Period Type and Length inputs, so the two cannot drift apart.
//
// Each bar costs one time comparison and ten value copies. The period is only
// looked up again when a bar reaches the start of the next period.

// (moved to top) #include "sierrachart.h"

// (replaced by the shared SCDLLName) SCDLLName("MishMashTrader Studies")

// Input indexes of the built-in Volume Weighted Average Price study
// (Studies3.cpp, scsf_VolumeWeightedAveragePrice).
const int VWAP_TIME_PERIOD_TYPE_INPUT_INDEX = 3;
const int VWAP_TIME_PERIOD_LENGTH_INPUT_INDEX = 4;

// VWAP plus the top and bottom of bands 1 to 4: subgraphs 0 to 8 in both the
// VWAP study and this study. Subgraph 9 is the period open.
const int VWAPEXT_NUMBER_OF_LINES = 9;
const int VWAPEXT_PERIOD_OPEN_SUBGRAPH_INDEX = 9;

#define VWAPEXT_DEFAULT_COLOR RGB(0, 128, 255)  // ECIVwap's default
#define VWAPEXT_PERIOD_OPEN_COLOR RGB(124, 252, 0)

/*==========================================================================*/
// "W-Open" for a 1 week period, "2W-Open" for 2 weeks, and so on.
SCString VWAPExt_GetPeriodOpenLabel(const unsigned int TimePeriodType, const int TimePeriodLength)
{
	const char* PeriodLetter;
	switch (TimePeriodType)
	{
		case TIME_PERIOD_LENGTH_UNIT_DAYS: PeriodLetter = "D"; break;
		case TIME_PERIOD_LENGTH_UNIT_WEEKS: PeriodLetter = "W"; break;
		case TIME_PERIOD_LENGTH_UNIT_MONTHS: PeriodLetter = "M"; break;
		case TIME_PERIOD_LENGTH_UNIT_QUARTERS: PeriodLetter = "Q"; break;
		case TIME_PERIOD_LENGTH_UNIT_YEARS: PeriodLetter = "Y"; break;
		default: return "Period Open";
	}

	SCString Label;
	if (TimePeriodLength > 1)
		Label.Format("%d%s-Open", TimePeriodLength, PeriodLetter);
	else
		Label.Format("%s-Open", PeriodLetter);

	return Label;
}

/*==========================================================================*/
SCSFExport scsf_VWAPExtensions(SCStudyInterfaceRef sc)
{
	// Inputs 1 to 3 are unused (they held a removed setting). The others keep
	// their indexes so saved charts load with their settings.
	SCInputRef Input_VWAPStudy = sc.Input[0];
	SCInputRef Input_SetAllColors = sc.Input[4];
	SCInputRef Input_AllColorsColor = sc.Input[5];
	SCInputRef Input_ShowPeriodOpen = sc.Input[11];
	SCInputRef Input_PeriodOpenLabel = sc.Input[12];

	// Extend vwap, then Extend stddev #1 to #4. Line N uses input 6 + (N + 1) / 2,
	// so each band's top and bottom share one input.
	const int EXTEND_INPUT_FIRST_INDEX = 6;
	const int NUMBER_OF_EXTEND_INPUTS = 5;

	SCSubgraphRef Subgraph_PeriodOpen = sc.Subgraph[VWAPEXT_PERIOD_OPEN_SUBGRAPH_INDEX];

	if (sc.SetDefaults)
	{
		sc.GraphName = "VWAP Extensions";
		sc.StudyDescription = "Draws the previous period's VWAP and bands of a built-in Volume Weighted Average Price study across the current period, and the current period's open.";
		sc.GraphRegion = 0;
		sc.ValueFormat = VALUEFORMAT_INHERITED;
		sc.ScaleRangeType = SCALE_SAMEASREGION;
		sc.AutoLoop = 0;
		sc.CalculationPrecedence = LOW_PREC_LEVEL;  // after the VWAP study

		const char* LineNames[VWAPEXT_NUMBER_OF_LINES] =
		{
			"VWAP Extension",
			"Top Band 1 Extension", "Bottom Band 1 Extension",
			"Top Band 2 Extension", "Bottom Band 2 Extension",
			"Top Band 3 Extension", "Bottom Band 3 Extension",
			"Top Band 4 Extension", "Bottom Band 4 Extension"
		};

		// Same look as ECIVwap's extensions: solid VWAP, dotted bands 1 and 3,
		// a shaded box for band 2 and a solid band 4.
		for (int LineIndex = 0; LineIndex < VWAPEXT_NUMBER_OF_LINES; ++LineIndex)
		{
			const int BandNumber = (LineIndex + 1) / 2;

			SCSubgraphRef Subgraph_Line = sc.Subgraph[LineIndex];
			Subgraph_Line.Name = LineNames[LineIndex];
			Subgraph_Line.DrawStyle = DRAWSTYLE_DASH;
			Subgraph_Line.LineStyle = (BandNumber == 1 || BandNumber == 3) ? LINESTYLE_DOT : LINESTYLE_SOLID;
			Subgraph_Line.LineWidth = 1;
			Subgraph_Line.PrimaryColor = VWAPEXT_DEFAULT_COLOR;
			Subgraph_Line.DrawZeros = false;
		}

		sc.Subgraph[3].DrawStyle = DRAWSTYLE_FILLRECTTOP_TRANSPARENT;
		sc.Subgraph[4].DrawStyle = DRAWSTYLE_FILLRECTBOTTOM_TRANSPARENT;

		// The name (the label) is set from the period on each full recalculation.
		Subgraph_PeriodOpen.Name = "Period Open";
		Subgraph_PeriodOpen.DrawStyle = DRAWSTYLE_DASH;
		Subgraph_PeriodOpen.LineStyle = LINESTYLE_SOLID;
		Subgraph_PeriodOpen.LineWidth = 1;
		Subgraph_PeriodOpen.PrimaryColor = VWAPEXT_PERIOD_OPEN_COLOR;
		Subgraph_PeriodOpen.DrawZeros = false;
		Subgraph_PeriodOpen.LineLabel = LL_DISPLAY_NAME | LL_NAME_ALIGN_RIGHT | LL_NAME_ALIGN_CENTER
			| LL_DISPLAY_VALUE | LL_VALUE_ALIGN_VALUES_SCALE;

		int DisplayOrder = 1;

		Input_VWAPStudy.Name = "VWAP Study";
		Input_VWAPStudy.SetStudyID(0);  // none, until one is picked
		Input_VWAPStudy.DisplayOrder = DisplayOrder++;

		const char* ExtendInputNames[NUMBER_OF_EXTEND_INPUTS] =
		{
			"Extend vwap", "Extend stddev #1", "Extend stddev #2", "Extend stddev #3", "Extend stddev #4"
		};

		for (int ExtendIndex = 0; ExtendIndex < NUMBER_OF_EXTEND_INPUTS; ++ExtendIndex)
		{
			SCInputRef Input_Extend = sc.Input[EXTEND_INPUT_FIRST_INDEX + ExtendIndex];
			Input_Extend.Name = ExtendInputNames[ExtendIndex];
			Input_Extend.SetYesNo(ExtendIndex == 0 || ExtendIndex == 2);  // VWAP and band 2
			Input_Extend.DisplayOrder = DisplayOrder++;
		}

		Input_ShowPeriodOpen.Name = "Show Period Open";
		Input_ShowPeriodOpen.SetYesNo(1);
		Input_ShowPeriodOpen.DisplayOrder = DisplayOrder++;

		Input_PeriodOpenLabel.Name = "Period Open Label (blank = automatic)";
		Input_PeriodOpenLabel.SetString("");
		Input_PeriodOpenLabel.DisplayOrder = DisplayOrder++;

		Input_SetAllColors.Name = "Set All Colors";
		Input_SetAllColors.SetYesNo(0);
		Input_SetAllColors.DisplayOrder = DisplayOrder++;

		Input_AllColorsColor.Name = "All Colors Color";
		Input_AllColorsColor.SetColor(VWAPEXT_DEFAULT_COLOR);
		Input_AllColorsColor.DisplayOrder = DisplayOrder++;

		return;
	}

	const int VWAPStudyID = Input_VWAPStudy.GetStudyID();
	if (VWAPStudyID == 0)
	{
		if (sc.IsFullRecalculation)
			sc.AddMessageToLog("VWAP Extensions: pick the VWAP Study in the study's Inputs.", 1);

		return;
	}

	int VWAPTimePeriodType = 0;
	int TimePeriodLength = 0;
	int IgnoreTimePeriod = 0;  // the VWAP never resets, so nothing to extend

	if (!sc.GetChartStudyInputInt(sc.ChartNumber, VWAPStudyID, VWAP_TIME_PERIOD_TYPE_INPUT_INDEX, VWAPTimePeriodType)
		|| !sc.GetChartStudyInputInt(sc.ChartNumber, VWAPStudyID, VWAP_TIME_PERIOD_LENGTH_INPUT_INDEX, TimePeriodLength)
		|| TimePeriodLength < 1)
	{
		if (sc.IsFullRecalculation)
			sc.AddMessageToLog("VWAP Extensions: could not read the VWAP study's Time Period inputs. Check that VWAP Study is a Volume Weighted Average Price study.", 1);

		return;
	}

	sc.GetChartStudyInputInt(sc.ChartNumber, VWAPStudyID, n_ACSIL::VWAP_IGNORE_TIME_PERIOD_TYPE_AND_LENGTH_INPUT_INDEX, IgnoreTimePeriod);

	const unsigned int TimePeriodType = static_cast<unsigned int>(VWAPTimePeriodType);

	SCFloatArray VWAPLines[VWAPEXT_NUMBER_OF_LINES];
	for (int LineIndex = 0; LineIndex < VWAPEXT_NUMBER_OF_LINES; ++LineIndex)
		sc.GetStudyArrayUsingID(VWAPStudyID, LineIndex, VWAPLines[LineIndex]);

	if (VWAPLines[0].GetArraySize() < sc.ArraySize)
		return;  // VWAP study not calculated yet

	SCFloatArrayRef VWAP = VWAPLines[0];

	if (sc.IsFullRecalculation)
	{
		if (Input_SetAllColors.GetYesNo())
		{
			for (int LineIndex = 0; LineIndex < VWAPEXT_NUMBER_OF_LINES; ++LineIndex)
				sc.Subgraph[LineIndex].PrimaryColor = Input_AllColorsColor.GetColor();
		}

		const SCString CustomLabel = Input_PeriodOpenLabel.GetString();
		if (!CustomLabel.IsEmpty())
			Subgraph_PeriodOpen.Name = CustomLabel;
		else if (IgnoreTimePeriod)
			Subgraph_PeriodOpen.Name = "Open";
		else
			Subgraph_PeriodOpen.Name = VWAPExt_GetPeriodOpenLabel(TimePeriodType, TimePeriodLength);
	}

	const bool ShowPeriodOpen = Input_ShowPeriodOpen.GetYesNo() != 0;

	bool LineIsExtended[VWAPEXT_NUMBER_OF_LINES];
	for (int LineIndex = 0; LineIndex < VWAPEXT_NUMBER_OF_LINES; ++LineIndex)
		LineIsExtended[LineIndex] = sc.Input[EXTEND_INPUT_FIRST_INDEX + (LineIndex + 1) / 2].GetYesNo() != 0;

	int StartIndex = sc.UpdateStartIndex;
	if (StartIndex < 1)
	{
		// Bar 0 has no prior period, and the chart can start part way through
		// a period, so the first bar's open is not that period's open.
		for (int SubgraphIndex = 0; SubgraphIndex <= VWAPEXT_PERIOD_OPEN_SUBGRAPH_INDEX; ++SubgraphIndex)
			sc.Subgraph[SubgraphIndex][0] = 0;

		StartIndex = 1;
	}

	// Same period boundaries as the VWAP study, which starts a new period when
	// a bar's period start differs from the prior bar's.
	SCDateTime PeriodStart = sc.GetStartOfPeriodForDateTime(sc.BaseDateTimeIn[StartIndex - 1], TimePeriodType, TimePeriodLength, 0);
	SCDateTime NextPeriodStart = sc.GetStartOfPeriodForDateTime(PeriodStart, TimePeriodType, TimePeriodLength, 1);

	for (int BarIndex = StartIndex; BarIndex < sc.ArraySize; ++BarIndex)
	{
		bool IsStartOfNewPeriod = false;

		if (!IgnoreTimePeriod && sc.BaseDateTimeIn[BarIndex] >= NextPeriodStart)
		{
			const SCDateTime BarPeriodStart = sc.GetStartOfPeriodForDateTime(sc.BaseDateTimeIn[BarIndex], TimePeriodType, TimePeriodLength, 0);
			IsStartOfNewPeriod = BarPeriodStart != PeriodStart;
			PeriodStart = BarPeriodStart;
			NextPeriodStart = sc.GetStartOfPeriodForDateTime(PeriodStart, TimePeriodType, TimePeriodLength, 1);
		}

		const float PriorVWAP = VWAP[BarIndex - 1];
		const float CurrentVWAP = VWAP[BarIndex];

		// A zero VWAP on the prior bar means it was before the VWAP study's
		// Start Date-Time, so there is no period to extend.
		const bool CopyPriorPeriod = IsStartOfNewPeriod && PriorVWAP != 0;

		for (int LineIndex = 0; LineIndex < VWAPEXT_NUMBER_OF_LINES; ++LineIndex)
		{
			SCFloatArrayRef Extension = sc.Subgraph[LineIndex];

			if (!LineIsExtended[LineIndex])
				Extension[BarIndex] = 0;
			else if (IsStartOfNewPeriod)
				Extension[BarIndex] = CopyPriorPeriod ? VWAPLines[LineIndex][BarIndex - 1] : 0;
			else
				Extension[BarIndex] = Extension[BarIndex - 1];
		}

		// The VWAP also starts on the first bar after its Start Date-Time.
		if (!ShowPeriodOpen || CurrentVWAP == 0)
			Subgraph_PeriodOpen[BarIndex] = 0;
		else if (IsStartOfNewPeriod || PriorVWAP == 0)
			Subgraph_PeriodOpen[BarIndex] = sc.Open[BarIndex];
		else
			Subgraph_PeriodOpen[BarIndex] = Subgraph_PeriodOpen[BarIndex - 1];
	}
}
}  // namespace mmt_VWAPExtensions
