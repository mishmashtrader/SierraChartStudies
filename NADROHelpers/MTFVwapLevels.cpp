// MTF(Multi Timeframe) VWAP Levels: plots Weekly, Monthly, Quarterly and Yearly VWAP levels on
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

#include "sierrachart.h"

SCDLLName("MishMashTrader Studies: MTF VWAP Levels")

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
