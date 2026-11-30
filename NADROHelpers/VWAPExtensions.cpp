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

#include "sierrachart.h"

SCDLLName("MishMashTrader Studies: VWAP Extensions")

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
