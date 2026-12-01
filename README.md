# MishMashTrader Studies for Sierra Chart

Four free custom studies for Sierra Chart, shared as source code under the MIT license.

| Study | Shows in Sierra as | What it does |
|---|---|---|
| [Risk Entry](#risk-entry) | Risk Entry | Hotkey trade entry sized so a stop beyond the last swing risks a fixed dollar amount, with up to 4 targets at R multiples |
| [VWAP Extensions](#vwap-extensions) | VWAP Extensions | Carries the previous period's VWAP and bands across the current period, plus the period's open. This is an Add-on to Sierra Chart's built-in Volume Weighted Average Price study |
| [MTF VWAP Levels](#mtf-vwap-levels) | MTF VWAP Levels | Weekly, Monthly, Quarterly and Yearly VWAP levels on one chart, read from the other charts in the chartbook |
| [Daily MGI](#daily-mgi) | Daily MGI | The day's market generated levels: overnight high/low, prior day high/low, IB, opening range, open, London open |

## Install

There are no prebuilt DLLs. You build the studies yourself with Sierra Chart's **Remote Build**, which compiles on Sierra's servers, so you don't need Visual Studio or any other compiler.

Pick **one** of the two options. Don't use both, or each study shows up twice.

### Option A: just the studies you want

Each study has its own file:

| Study | File |
|---|---|
| Risk Entry | `RiskEntry.cpp` |
| VWAP Extensions | `VWAPExtensions.cpp` |
| MTF VWAP Levels | `MTFVwapLevels.cpp` |
| Daily MGI | `DailyMGI.cpp` |

1. Download the file and put it in your Sierra Chart **ACS_Source** folder (for example `C:\SierraChart\ACS_Source`).
2. In Sierra Chart choose **Analysis >> Build Custom Studies DLL**.
3. Click **Select Files**, choose the file, then choose **Build >> Remote Build** (called **Remote Build - Standard** in newer versions). The window says when the build has finished, or shows the error if it failed.
4. On a chart choose **Analysis >> Studies >> Add Custom Study**, expand **MishMashTrader Studies** and add the study.

Repeat for each study you want. They all appear under the same **MishMashTrader Studies** heading.

### Option B: all four in one file

1. Download `MishMashTraderStudies.cpp` and put it in your **ACS_Source** folder.
2. Build it the same way: **Analysis >> Build Custom Studies DLL**, **Select Files**, choose the file, **Build >> Remote Build** (or **Remote Build - Standard**).
3. Add the studies from **Analysis >> Studies >> Add Custom Study >> MishMashTrader Studies**.

If you switch from Option A to Option B later, delete the single-study DLLs (for example `MishMashTraderRiskEntry_64.dll`) from your Sierra Chart **Data** folder first. Do this especially for Risk Entry: two copies of it on a chart would both act on a hotkey.

### If the build or the study doesn't show up

- Remote Build needs Sierra Chart to be logged in with an active account.
- If the DLL is in use from an earlier build, choose **Build >> Release All DLLs and Deny Load** in the Build window, build again, then **Build >> Allow Load DLLs**.
- The Build window shows any error with the file and line it came from.

---

## Risk Entry

A hotkey-driven trade entry. You press a key, and it sends a market order sized so that a stop beyond the most recent swing risks a fixed dollar amount, with up to 4 limit targets at R multiples.

**Test it in Trade Simulation Mode first, with your own symbol and settings, before trading live.** Orders follow Sierra's global Simulation Mode switch, so they go live as soon as simulation is off.

### Setup

1. Add **Risk Entry** to your trading chart and set **Risk Amount ($)** and **Maximum Quantity**.
2. Turn on **Trade >> Auto Trading Enabled - Global** and **Trade >> Auto Trading Enabled - Chart**.
3. Check the hotkeys below don't clash with your own shortcuts in **Global Settings >> Customize Keyboard Shortcuts**. A Sierra shortcut on the same keys can take the press first. You can change every key in the study's **Hotkeys** inputs.

### Hotkeys

Click into the chart, then press the key. Sierra sends key presses only to the chart that has focus, so you can have Risk Entry on as many charts as you like and only the chart you're on acts.

| Key (default) | Action |
|---|---|
| Ctrl+Shift+J | **Change Direction**: switch between LONG and SHORT. It starts as LONG each time the chartbook loads. |
| Ctrl+Shift+E | **Execute**: send the entry for the selected side. |
| Ctrl+Shift+X | **Execute 0.5X**: the same, with the stop twice as far away. The risk amount stays the same, so you get half the size (rounded down) and the targets are R multiples of the wider stop. It refuses if Execute would send only 1 contract. |
| Ctrl+Shift+K | **Add 1**: while in a position entered by this study, add 1 contract at market with its own target 0.5R beyond the first target and its own stop at your working stop's price, paired OCO. |
| Ctrl+Shift+R | **Default Stop**: send the stop line back to the swing. |

Execute, Execute 0.5X and Add 1 ignore a second press within 1 second, so holding a key down can't send a second order.

### How an entry is built

1. **Entry price**: the Ask for a buy, the Bid for a sell.
2. **Stop**: the most recent swing low (buy) or swing high (sell) at least *Minimum Swing Distance* ticks beyond price, plus *Stop Offset* ticks. A swing low is a bar whose low is lower than the *Swing Strength* bars before it and no higher than the same number of bars after it. If no swing is found within *Maximum Bars to Search Back*, it falls back to the lowest low / highest high of the last 20 bars (or refuses, if you set that input to No).
3. **Size**: `floor(Risk Amount / (stop distance in ticks × $ per tick + commission))`, capped at *Maximum Quantity*. If even 1 contract risks more than the amount, nothing is sent.
4. **Targets**: limit orders at 2R / 4R / 6R / 8R by default, 25% of the size each. Leftover contracts go to the nearest targets first, so 1 contract goes to T1, 2 to T1 and T2, and 5 to 2/1/1/1.
5. **Stops**: by default one "Stop All" order covers the whole position and shrinks as targets fill. Set **Use One Common Stop for All Contracts** to No to pair each target with its own stop instead.

### The stop line

The stop for the selected side is drawn as a line labelled **Long Stop** or **Short Stop**.

- Left alone, it follows the swing.
- Drag it (or double-click it and type a price) and it stays where you put it. Size and targets then use that price, and the status box shows `(line)` after the stop.
- Execute always uses the price the line shows when you press.
- **Default Stop** (Ctrl+Shift+R), deleting the line, or sending an entry puts it back on the swing.
- If a dragged line is on the wrong side of price, Execute refuses and says why.

The status box shows the side, what Execute would send (for example `Buy: 6 @ ~5012.25  Stop 5006.50  Risk $172.50`), and whether orders go to **Simulation** or **LIVE**. Every order and every refusal is written to the Message Log.

### While in a position

The stop line is hidden (your working stop order is the stop now), and the status box shows the position, the stop's risk in dollars and R, and open P/L in dollars and R. 1R is the distance from your average fill price to the stop sent with the entry.

### Inputs

| Group | Input | Default |
|---|---|---|
| General | Enabled | Yes |
| | Allow Entry When Position or Orders Exist | No |
| Risk and Size | Risk Amount ($) | 350 |
| | Commission per Contract, Round Trip ($) | 0 |
| | Maximum Quantity | 10 |
| Stop | Swing Strength (Bars Each Side) | 3 |
| | Maximum Bars to Search Back for Swing | 100 |
| | Minimum Swing Distance From Price (Ticks) | 2 |
| | Stop Offset Beyond Swing (Ticks) | 1 |
| | If No Swing Found, Use Lowest Low / Highest High | Yes |
| | Bars for Lowest Low / Highest High | 20 |
| | Use One Common Stop for All Contracts | Yes |
| | Use Draggable Stop Lines | Yes |
| | Reset Stop Line to Swing After Entry | Yes |
| Targets | Target 1 / 2 / 3 / 4 (R Multiple) | 2 / 4 / 6 / 8 |
| | Target 1 % / 2 % / 3 % of Quantity | 25 / 25 / 25 (Target 4 gets the rest) |
| Hotkeys | Hotkey Modifier | Ctrl+Shift (or Ctrl, Shift, Alt, Ctrl+Alt, Alt+Shift, None) |
| | Key: Change Direction / Execute / Execute 0.5X / Add 1 / Default Stop | J / E / X / K / R (any letter, F1 to F12, or Off) |
| Display | Text - Show on Right Side | Yes |
| | Text position from edge / from bottom | 5 / 95 |
| | Number of Bars to Draw Stop Lines (Fixed Lines Only) | 20 |

### Good to know

- By default it refuses to enter if you already have a position or working orders on the symbol.
- Targets and stops are prices worked out from the Ask/Bid when you press, so slippage moves the real R multiples slightly.
- The swing is found on the chart's own bars, so it depends on the chart's timeframe and can change while the current bar forms. The stop line always shows the stop you'd get.
- The stop line isn't saved with the chartbook. It is redrawn at the swing when the chart opens.

---

## VWAP Extensions

Carries the previous period's VWAP and bands across the current period, and draws the current period's open, for Sierra Chart's built-in **Volume Weighted Average Price** study.

**Why it exists:** I didn't want to use the ECIVwap study because it isn't maintained or kept up to date. The only thing we really need that Sierra Chart's built-in Volume Weighted Average Price study doesn't have is the previous period's values. So I made this study as an add-on to Sierra's built-in VWAP.

### What it draws

| Line | Value |
|---|---|
| VWAP Extension | The VWAP on the last bar of the previous period |
| Top / Bottom Band 1 to 4 Extension | Each band on the last bar of the previous period |
| Period Open | The open of the current period's first bar, labelled W-Open, M-Open and so on |

- Each line is flat across the period and steps on the bar where the VWAP resets.
- Values are copied from the VWAP study, so they match it exactly, including Base On Underlying Data, the band method and the multipliers.
- The first period on the chart has nothing before it, so nothing is extended there.

### Setup

1. Add the built-in **Volume Weighted Average Price** study, for example Time Period Type **Weeks**, Length **1**.
2. Add **VWAP Extensions** to the same chart and set **VWAP Study** to that VWAP.
3. For two VWAPs on one chart (say weekly and monthly), add one VWAP Extensions for each.

### Inputs

| Input | Default | Notes |
|---|---|---|
| VWAP Study | None | The VWAP study to extend. Its Time Period Type and Length set the periods. Nothing is drawn until one is picked |
| Extend vwap | Yes | |
| Extend stddev #1 to #4 | No / Yes / No / No | Each turns that band's top and bottom extension on or off |
| Show Period Open | Yes | |
| Period Open Label | blank | Blank labels it from the period. Type your own text to override |
| Set All Colors | No | Yes colours every extension line with the colour below |
| All Colors Color | Blue | |

To hide a single line, or change its colour or style, use the study's Subgraphs tab.

### Troubleshooting

- **Message Log says it couldn't read the Time Period inputs:** VWAP Study isn't pointing at a Volume Weighted Average Price study.
- **Lines step on a different bar from the VWAP:** VWAP Study is pointing at a different VWAP from the one you're comparing against.

---

## MTF VWAP Levels

One study on your trading chart that plots the Weekly, Monthly, Quarterly and Yearly VWAP levels, read from other charts in the same chartbook. It replaces a stack of Study Subgraph overlays.

### What it draws

Eight lines for each timeframe (32 in all), grouped by timeframe in the Subgraphs tab:

| Line | Read from the source chart |
|---|---|
| W-VWAP | The VWAP |
| W+1 / W-1 | VWAP Top / Bottom Band 2 (1 standard deviation with the setup below) |
| W+2 / W-2 | VWAP Top / Bottom Band 4 (2 standard deviations) |
| WPVAH / WPVAL | Top / Bottom Band 2 on the last bar of the previous week |
| W-Open | The open of the first bar of the current week |

Monthly (M), Quarterly (Q) and Yearly (Y) work the same way.

Default look: thin lines with the name at the right end. W-VWAP, W+1 and W-1 are drawn as **Line** and the four Open lines as **Dash**, all in the **Alternate** line style, so they show their history across the chart. All the other lines are solid and run from the last bar to the right edge. Weekly is orange, Monthly magenta, Quarterly green and Yearly blue. Change any line in the Subgraphs tab, or set its Draw Style to **Ignore** to hide just that one line.

### Setup

1. Make a chart for each timeframe you want, in the same chartbook, for example a 30-minute chart for Weekly, 2-hour for Monthly, 4-hour for Quarterly and Daily for Yearly.
2. On each one, add the built-in **Volume Weighted Average Price** study with the matching Time Period Type (Weeks, Months, Quarters, Years). Set the band method to **VWAP Variance** with Band 1 to 4 multipliers **0.5 / 1.0 / 1.5 / 2.0**. Bands 2 and 4 must be calculated but don't need to be visible.
3. Add **MTF VWAP Levels** to your trading chart. For each timeframe, pick the chart and then its VWAP study, the same way you would on Sierra's Study Subgraph overlay.
4. Leave **VWAP Study** unpicked for any timeframe you don't use. That timeframe is then off and draws nothing.

All the charts have to be open in the same chartbook.

### Inputs

The inputs are grouped under headings: one group each for Weekly, Monthly, Quarterly and Yearly, then Bands.

| Group | Input | Default | Notes |
|---|---|---|---|
| Weekly / Monthly / Quarterly / Yearly | Enable Current VWAP Levels | Yes | No hides that timeframe's current VWAP, +1 / -1 and +2 / -2, and keeps PVAH, PVAL and the Open. Handy early in a new period, when the current levels sit on top of each other |
| | VWAP Study (Chart / Study) | none | The source chart and its VWAP study. Until both are picked, that timeframe draws nothing. To turn a whole timeframe off, clear its chart (set it to 0) |
| Bands | +1 / -1 Band Number | 2 | Which VWAP band is ±1 standard deviation |
| | +2 / -2 Band Number | 4 | Which VWAP band is ±2 standard deviations |
| | PVAH / PVAL Band Number | 2 | Which band, on the previous period's last bar, is PVAH / PVAL |

If your VWAP bands are set up differently, change the three band-number inputs.

### Good to know

- Each bar takes its value from the source chart's bar that contains its time, the same rule Sierra's Study Subgraph overlays use. So the last bar shows exactly what the source chart shows.
- On historical bars a value is the source bar's value at its close, so the history of a line can be up to one source bar ahead of what you'd have seen live. The current levels aren't affected.
- If a source chart or study can't be found, the Message Log says which timeframe. You may see that once while the chartbook is still loading. It's harmless if the lines then appear.
- It costs very little: it doesn't read volume at price itself, and a timeframe with no VWAP Study picked never reads another chart.

---

## Daily MGI

Plots the day's Market Generated Information levels.

### Levels

| Level | Shown | How |
|---|---|---|
| ONH, ONL | From the RTH open | High and low from the Globex open to the RTH open |
| PDH, PDL | All day | Prior day's RTH high and low |
| IBH, IBL | Once the IB is set | Initial balance high and low |
| IB Mid | Once the IB is set | Halfway between IBH and IBL |
| IB 50% upper / lower | Once the IB is set | IBH + 50% of the IB range, and IBL − 50% |
| Open | From the RTH open | First RTH trade |
| London Open | From the London open | First trade at or after the London open |
| OR High, OR Low | Once the OR is set | Opening range high and low |
| OR Mid | Once the OR is set | Halfway between OR High and OR Low |

The trading day starts at the Globex open, so Sunday evening belongs to Monday, and Monday's PDH and PDL are Friday's RTH.

Each level is its own subgraph, labelled with its name at the right of the last bar. To hide one, set its Draw Style to Ignore in the study settings. You can change its colour, line style or label there too.

### Setup

1. Use a chart with a **24-hour session**. Any bar type works: time, tick, volume or range.
2. Keep **Intraday Data Storage Time Unit** at 1 tick (Global Settings >> Data/Trade Service Settings) so the session cutoffs are exact.
3. Add **Daily MGI** and check the session times below match your chart's time zone.

### Inputs

| Input | Default |
|---|---|
| Globex Open Time (chart time zone) | 18:00 |
| London Open Time | 03:00 |
| RTH Open Time | 09:30 |
| RTH Close Time | 16:00 |
| IB Extension % | 50 (the label follows it, for example "IB 100%") |
| Opening Range Length (Minutes) | 5 |
| Initial Balance Length (Minutes) | 60 |
| Number of Days to Display (0 = All) | 3 |

The defaults are US Eastern time. If your chart is in Central time, use 17:00 / 02:00 / 08:30 / 15:00. The London open is 03:00 ET most of the year, but moves to 02:00 or 04:00 ET for a week or two in March and October/November, when the US and UK change clocks on different dates.

### Good to know

- Bars that straddle a cutoff (Globex open, London open, RTH open, end of OR and IB, RTH close) are split at the exact time using the chart's tick data, so levels are exact on any bar type.
- The first, partial day on the chart is skipped, so levels start from the first complete day.
- Lines break between days instead of joining.

---

## License

MIT. See [LICENSE](LICENSE). Use, change and share them freely. These studies are provided as is, with no warranty, and nothing here is trading advice. You are responsible for every order you send.

Sierra Chart's own headers (`sierrachart.h` and the files it includes) are not part of this package. They come with your Sierra Chart install.
