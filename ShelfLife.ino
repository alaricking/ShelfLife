// ============================================================
// ShelfLife
// ============================================================
// An e-ink literary quote display for the Inkplate 6 Motion.
// Shows a random quote from a CSV file, with a timeline showing
// the year of the quote. Changes the quote on a timer, protects
// itself when the battery gets low, and sleeps between updates
// to last for months on a single charge.
// ============================================================
//
// How it works:
//   1. The device wakes up on a timer.
//   2. It picks the next quote (in order, or shuffled randomly).
//   3. It draws the quote, the author, and a timeline on screen.
//   4. It sets an alarm for the next wake-up and goes to sleep.
//
// What you need on the SD card:
//   - quotes.csv (your quotes, one per line, no header row)
//     Format: quote,author,year
//     Example: "Left home at 11pm. Nice and early.", Cornwall, 1982
//
// Files the device creates on the SD card (don't edit these):
//   - index.txt    (remembers where it is in the list)
//   - shuffle.txt  (the random order, only in random mode)
//   - lowbatt.flag (only exists while battery is low)
//
// If you update the CSV, the device detects the change
// automatically and rebuilds everything on the next wake.
// ============================================================

#include "InkplateMotion.h"
#include "DMMonoRegular15pt7b.h"        // Smaller font for timeline year labels
#include "PublicSansMedium25pt7b.h"     // Main font for quote text
#include "PublicSans_Bold18pt7b.h"      // Bold font for author names

Inkplate inkplate;

// ============================================================
// SETTINGS - change these to suit your needs
// ============================================================

// How many minutes between quote changes.
// 1 = every minute (good for testing)
// 720 = twice a day
// 1440 = once a day
#define WAKE_INTERVAL_MINUTES 720

// How to pick quotes:
// 0 = in order (first to last, then start again)
// 1 = random shuffle (every quote shown once before any repeats)
#define RANDOM_MODE 1

// Set to 1 to show a fixed test quote (ignores the CSV).
// Useful for checking fonts and layout without needing an SD card.
#define CALIBRATION_MODE 0

// If the battery drops below this voltage, the screen shows a
// warning and the device stops updating until it's charged.
// 3.4V is about 12% remaining on a typical LiPo battery.
#define LOW_BATTERY_VOLTAGE 3.4f

// ============================================================
// SCREEN LAYOUT - all measurements in pixels
// ============================================================

// The Inkplate 6 Motion screen is 1024 x 758 pixels.
const int16_t PAGE_WIDTH        = 1024;
const int16_t PAGE_HEIGHT       = 758;

// Margins around the content area.
const int16_t LEFT_MARGIN       = 60;
const int16_t RIGHT_MARGIN      = 60;
const int16_t TOP_QUOTE_Y       = 100;   // Where the quote text starts (from top)
const int16_t BOTTOM_MARGIN     = 30;

// How much space to reserve at the bottom for the year timeline.
const int16_t TIMELINE_HEIGHT   = 80;

// Gap between the end of the quote and the author name.
const int16_t AUTHOR_GAP        = 10;

// Line spacing for quote text and author text.
const int16_t QUOTE_LINE_HEIGHT  = 60;
const int16_t AUTHOR_LINE_HEIGHT = 55;

// ============================================================
// TIMELINE - the year range shown at the bottom of the screen
// ============================================================

const uint16_t TIMELINE_START_YEAR = 1982;
const uint16_t TIMELINE_END_YEAR   = 2000;

// ============================================================
// INTERNAL STUFF - you probably don't need to change these
// ============================================================

// The maximum number of quotes the device can handle.
#define MAX_QUOTES 2000

// Each quote in the index stores its year, where it starts in
// the CSV file (byte position), and how long that line is.
struct QuoteIndex {
  uint16_t year;
  uint32_t fileOffset;
  uint16_t lineLength;
};

// This array holds the index while it's being built.
// It's only filled during the first boot or when the CSV changes.
QuoteIndex quoteIndex[MAX_QUOTES];
int quoteCount = 0;

// The saved state is written to index.txt on the SD card so the
// device remembers where it was after sleeping.
struct SavedState {
  int      currentPosition;   // Which position in the list (0, 1, 2...)
  int      quoteIdx;          // Which line in the CSV this maps to
  uint32_t fileOffset;        // Where that line starts in the file
  uint16_t lineLength;        // How long that line is
  uint16_t year;              // The year of the quote
  int      totalCount;        // Total number of quotes in the CSV
  uint32_t csvFileSize;       // Size of the CSV file (to detect changes)
  int      wakeCount;         // Not currently used, kept for future use
  bool     valid;             // Whether this state was loaded successfully
};

// ============================================================
// FUNCTION DECLARATIONS
// (These tell the compiler what functions exist before we
//  define them further down in the file.)
// ============================================================

void    drawPage(const char *quoteText, const char *authorText,
                 uint16_t quoteYear);
void    drawLowBatteryWarning();
void    drawCalibrationQuote();
void    drawTimeline(uint16_t quoteYear);

int16_t drawWrappedText(const char *text,
                        int16_t x, int16_t y,
                        int16_t maxWidth, int16_t lineHeight,
                        int16_t maxBottomY,
                        bool *truncatedOut);

bool    buildFullIndex(const char *filename);
bool    readQuoteByOffset(uint32_t offset, uint16_t len,
                          String &outQuote, String &outAuthor,
                          uint16_t &outYear);
void    parseCSVLine(const String &line,
                     String &quote, String &author, String &yearStr);
void    configureWakeAlarm();
void    deepSleep();

SavedState readSavedState();
void       writeSavedState(int pos, int qIdx, uint32_t offset,
                           uint16_t len, uint16_t year,
                           int total, uint32_t csvSize, int wakeCount);
uint32_t   getCSVFileSize();

void    buildShuffleFile(int total);
int     readShuffleEntry(int position);

// ============================================================
// MAIN SETUP - runs every time the device wakes up
// ============================================================

void setup()
{
  // Start up the screen in black and white mode.
  inkplate.begin(INKPLATE_BLACKWHITE);
  inkplate.setTextColor(BLACK);

  // Start up the real-time clock.
  // We check if an alarm woke us up (true) or if the user pressed
  // the power button (false). We need to know this later.
  inkplate.rtc.begin(RTC_HOURFORMAT_24);
  bool alarmWake = inkplate.rtc.checkForAlarm(true);

  // If the clock has never been set, give it a default time.
  // The actual time doesn't matter for our purposes, but the
  // alarm system needs the clock to be running.
  if (!inkplate.rtc.isRTCSet())
  {
    inkplate.rtc.setTime(0, 0, 0, 0);
    inkplate.rtc.setDate(1, 1, 25, RTC_WEEKDAY_WEDNESDAY);
    inkplate.rtc.rtcSetFlag();
  }

  // --------------------------------------------------------
  // LOW BATTERY CHECK
  // If the battery is running low, show a warning and go to
  // sleep. The device will keep waking every minute to check
  // the voltage. Once it's charged enough, it resumes normally
  // without needing the power button.
  // --------------------------------------------------------
  float vBat = inkplate.readBattery();
  if (vBat > 0.5f && vBat < LOW_BATTERY_VOLTAGE)
  {
    // Check if we've already shown the warning (there's a flag
    // file on the SD card). No point refreshing the screen every
    // minute with the same message.
    bool sdReady = inkplate.microSDCardInit();
    bool warningShown = false;

    if (sdReady)
    {
      File flagFile = inkplate.sdFat.open("lowbatt.flag", O_RDONLY);
      if (flagFile)
      {
        warningShown = true;
        flagFile.close();
      }
    }

    // First time low: draw the warning and create the flag file.
    if (!warningShown)
    {
      drawLowBatteryWarning();

      if (sdReady)
      {
        File flagFile = inkplate.sdFat.open("lowbatt.flag", O_WRONLY | O_CREAT);
        if (flagFile) flagFile.close();
      }
    }

    // Set alarm to wake every minute so we can keep checking.
    inkplate.rtc.enableAlarm(0, 0, 0, 0, RTC_ALARM_A,
                             RTC_ALARMMASK_DATEWEEKDAY |
                             RTC_ALARMMASK_HOURS |
                             RTC_ALARMMASK_MINUTES);
    inkplate.rtc.enableAlarmInterrupt(NULL);

    // Power down and sleep.
    HAL_PWREx_DisableUSBVoltageDetector();
    HAL_PWREx_ControlStopModeVoltageScaling(PWR_REGULATOR_SVOS_SCALE5);
    deepSleep();
    return;
  }

  // --------------------------------------------------------
  // BATTERY DISPLAY ON MANUAL POWER-ON
  // If the user pressed the power button (not an alarm wake),
  // show the battery percentage for 2 seconds before continuing.
  // --------------------------------------------------------
  if (!alarmWake)
  {
    float percent = (vBat - 3.3f) / (4.1f - 3.3f) * 100.0f;
    if (percent < 0.0f) percent = 0.0f;
    if (percent > 100.0f) percent = 100.0f;

    inkplate.clearDisplay();
    inkplate.setFont(&PublicSansMedium25pt7b);
    inkplate.setTextSize(1);

    char battStr[16];
    snprintf(battStr, sizeof(battStr), "Battery: %d%%", (int)percent);

    // Centre the text on screen.
    int16_t x1, y1;
    uint16_t w, h;
    inkplate.getTextBounds(battStr, 0, 0, &x1, &y1, &w, &h);
    inkplate.setCursor((PAGE_WIDTH - (int16_t)w) / 2, PAGE_HEIGHT / 2);
    inkplate.print(battStr);
    inkplate.display();
    delay(2000);
  }

  // --------------------------------------------------------
  // SEED THE RANDOM NUMBER GENERATOR
  // Use the current date and time so we get a different shuffle
  // each time the quotes are reshuffled.
  // --------------------------------------------------------
  uint8_t h, m, s, d, mn, y, wk;
  uint32_t ss;
  inkplate.rtc.getTime(&h, &m, &s, &ss, NULL, NULL);
  inkplate.rtc.getDate(&d, &mn, &y, &wk);
  unsigned long seed = (unsigned long)d * 86400UL
                     + (unsigned long)h * 3600UL
                     + (unsigned long)m * 60UL
                     + (unsigned long)s;
  randomSeed(seed);

  // --------------------------------------------------------
  // OPEN THE SD CARD
  // --------------------------------------------------------
  bool sdOK = inkplate.microSDCardInit();

  // Clean up the low-battery flag if it exists. This means the
  // device was previously in low-battery mode and has now recovered.
  if (sdOK)
  {
    inkplate.sdFat.remove("lowbatt.flag");
  }

  // --------------------------------------------------------
  // FIGURE OUT WHICH QUOTE TO SHOW
  // --------------------------------------------------------

  // These variables will hold everything we need for this wake.
  int      currentPos   = 0;      // Our position in the list
  int      quoteIdx     = 0;      // Which CSV line to display
  uint32_t quoteOffset  = 0;      // Where that line starts in the file
  uint16_t quoteLen     = 0;      // How long that line is
  uint16_t quoteYear    = 0;      // The year of the quote
  int      totalCount   = 0;      // How many quotes there are
  uint32_t csvSize      = 0;      // Size of the CSV file
  bool     needFullIndex = true;  // Do we need to read the whole CSV?

  if (sdOK)
  {
    csvSize = getCSVFileSize();
    SavedState saved = readSavedState();

    // If we have a valid saved state and the CSV hasn't changed,
    // we can skip reading the entire file. This is much faster
    // and saves battery.
    if (saved.valid && saved.csvFileSize == csvSize && saved.totalCount > 0)
    {
      // FAST PATH: we know where we are, just move to the next quote.
      totalCount = saved.totalCount;
      currentPos = saved.currentPosition + 1;

      // If we've reached the end, go back to the start.
      // In random mode, generate a fresh shuffle order.
      if (currentPos >= totalCount)
      {
        currentPos = 0;
        if (RANDOM_MODE)
        {
          buildShuffleFile(totalCount);
        }
      }

      // In random mode, look up which CSV line to show.
      // In sequential mode, the line number is just our position.
      if (RANDOM_MODE)
      {
        quoteIdx = readShuffleEntry(currentPos);
        if (quoteIdx < 0) quoteIdx = 0;
      }
      else
      {
        quoteIdx = currentPos;
      }

      // Open the CSV and scan to the right line.
      File file = inkplate.sdFat.open("quotes.csv", O_RDONLY);
      if (file)
      {
        // Skip the BOM (byte order mark) if the file has one.
        // Some text editors add this invisible marker at the start.
        uint32_t filePos = 0;
        if (file.available() >= 3)
        {
          uint8_t bom[3];
          file.read(bom, 3);
          if (bom[0] == 0xEF && bom[1] == 0xBB && bom[2] == 0xBF)
          {
            filePos = 3;
          }
          else
          {
            file.seek(0);
            filePos = 0;
          }
        }

        // Read through the file line by line until we reach
        // the one we want. Skip blank lines and comments.
        int validLine = 0;
        while (file.available())
        {
          uint32_t lineStart = filePos;
          String line = file.readStringUntil('\n');
          filePos += line.length() + 1;

          line.trim();
          if (line.length() == 0 || line.charAt(0) == '#') continue;

          if (validLine == quoteIdx)
          {
            quoteOffset = lineStart;
            quoteLen    = line.length();

            // Parse just the year from this line.
            String q, a, yr;
            parseCSVLine(line, q, a, yr);
            quoteYear = (uint16_t)yr.toInt();
            needFullIndex = false;
            break;
          }
          validLine++;
        }
        file.close();
      }
    }
  }

  if (needFullIndex && sdOK)
  {
    // SLOW PATH: first boot, or the CSV file has changed.
    // Read the entire CSV and build an index of every quote.
    // This only happens once, then we use the fast path above.

    // Delete old state files so we start fresh.
    inkplate.sdFat.remove("index.txt");
    inkplate.sdFat.remove("shuffle.txt");

    if (buildFullIndex("quotes.csv"))
    {
      totalCount = quoteCount;
      csvSize    = getCSVFileSize();
      currentPos = 0;

      // In random mode, create a shuffle file.
      if (RANDOM_MODE)
      {
        buildShuffleFile(totalCount);
        quoteIdx = readShuffleEntry(0);
        if (quoteIdx < 0) quoteIdx = 0;
      }
      else
      {
        quoteIdx = 0;
      }

      quoteOffset = quoteIndex[quoteIdx].fileOffset;
      quoteLen    = quoteIndex[quoteIdx].lineLength;
      quoteYear   = quoteIndex[quoteIdx].year;
    }
  }

  // Save our position so we know where to pick up next time.
  if (sdOK && totalCount > 0)
  {
    writeSavedState(currentPos, quoteIdx, quoteOffset, quoteLen,
                    quoteYear, totalCount, csvSize, 0);
  }

  // --------------------------------------------------------
  // READ THE QUOTE TEXT
  // Now we know where the quote is in the file, read it.
  // --------------------------------------------------------
  String quoteText, authorText;
  bool haveQuote = false;

  if (sdOK && totalCount > 0)
  {
    uint16_t yr;
    haveQuote = readQuoteByOffset(quoteOffset, quoteLen,
                                   quoteText, authorText, yr);
  }

  // --------------------------------------------------------
  // DRAW THE SCREEN
  // --------------------------------------------------------
  if (CALIBRATION_MODE == 1)
  {
    drawCalibrationQuote();
  }
  else if (haveQuote)
  {
    drawPage(quoteText.c_str(), authorText.c_str(), quoteYear);
  }
  else
  {
    drawPage("No quotes loaded from SD.", "System", 0);
  }

  // --------------------------------------------------------
  // SET THE ALARM AND GO TO SLEEP
  // --------------------------------------------------------
  configureWakeAlarm();

  HAL_PWREx_DisableUSBVoltageDetector();
  HAL_PWREx_ControlStopModeVoltageScaling(PWR_REGULATOR_SVOS_SCALE5);
  deepSleep();
}

// This never runs. The device sleeps after setup() and restarts
// from the top of setup() when it wakes up.
void loop() {}

// ============================================================
// LOW BATTERY WARNING
// Shows "Battery low. Please charge." centred on screen.
// ============================================================

void drawLowBatteryWarning()
{
  inkplate.clearDisplay();
  inkplate.setFont(&PublicSansMedium25pt7b);
  inkplate.setTextSize(1);

  const char *msg = "Battery low. Please charge.";

  // Work out where to put the text so it's centred.
  int16_t x1, y1;
  uint16_t w, h;
  inkplate.getTextBounds(msg, 0, 0, &x1, &y1, &w, &h);

  inkplate.setCursor((PAGE_WIDTH - (int16_t)w) / 2, PAGE_HEIGHT / 2);
  inkplate.print(msg);
  inkplate.display();
}

// ============================================================
// SAVED STATE - reading and writing index.txt
// ============================================================
// The state is stored as one line of comma-separated numbers:
// position, quoteIdx, fileOffset, lineLength, year, totalCount, csvFileSize, wakeCount

SavedState readSavedState()
{
  SavedState s;
  s.valid = false;
  s.wakeCount = 0;

  File f = inkplate.sdFat.open("index.txt", O_RDONLY);
  if (!f) return s;

  String contents = f.readStringUntil('\n');
  f.close();
  contents.trim();

  if (contents.length() == 0) return s;

  // Find the 7 commas that separate the 8 values.
  int p[7];
  int lastPos = 0;
  for (int i = 0; i < 7; i++)
  {
    p[i] = contents.indexOf(',', lastPos);
    if (p[i] < 0) return s;   // Not enough commas, file is bad.
    lastPos = p[i] + 1;
  }

  // Pull out each value.
  s.currentPosition = contents.substring(0, p[0]).toInt();
  s.quoteIdx        = contents.substring(p[0] + 1, p[1]).toInt();
  s.fileOffset      = (uint32_t)contents.substring(p[1] + 1, p[2]).toInt();
  s.lineLength      = (uint16_t)contents.substring(p[2] + 1, p[3]).toInt();
  s.year            = (uint16_t)contents.substring(p[3] + 1, p[4]).toInt();
  s.totalCount      = contents.substring(p[4] + 1, p[5]).toInt();
  s.csvFileSize     = (uint32_t)contents.substring(p[5] + 1, p[6]).toInt();
  s.wakeCount       = contents.substring(p[6] + 1).toInt();
  s.valid           = true;

  return s;
}

void writeSavedState(int pos, int qIdx, uint32_t offset,
                     uint16_t len, uint16_t year,
                     int total, uint32_t csvSize, int wakeCount)
{
  // Delete the old file and write a fresh one.
  inkplate.sdFat.remove("index.txt");

  File f = inkplate.sdFat.open("index.txt", O_WRONLY | O_CREAT);
  if (!f) return;

  f.print(pos);       f.print(',');
  f.print(qIdx);      f.print(',');
  f.print(offset);    f.print(',');
  f.print(len);       f.print(',');
  f.print(year);      f.print(',');
  f.print(total);     f.print(',');
  f.print(csvSize);   f.print(',');
  f.print(wakeCount);

  f.close();
}

// Returns the size of quotes.csv in bytes.
// Used to detect whether the file has changed since last boot.
uint32_t getCSVFileSize()
{
  File f = inkplate.sdFat.open("quotes.csv", O_RDONLY);
  if (!f) return 0;
  uint32_t sz = f.size();
  f.close();
  return sz;
}

// ============================================================
// SHUFFLE FILE
// Creates a random order for the quotes and saves it to
// shuffle.txt. Uses the Fisher-Yates algorithm, which
// guarantees every quote appears exactly once per cycle.
// ============================================================

void buildShuffleFile(int total)
{
  if (total > MAX_QUOTES) total = MAX_QUOTES;

  // Fill with numbers 0, 1, 2, 3... using the quoteIndex array
  // as temporary scratch space to avoid allocating more memory.
  for (int i = 0; i < total; i++)
  {
    quoteIndex[i].fileOffset = (uint32_t)i;
  }

  // Shuffle: swap each position with a random earlier position.
  for (int i = total - 1; i > 0; i--)
  {
    int j = random(i + 1);
    uint32_t tmp = quoteIndex[i].fileOffset;
    quoteIndex[i].fileOffset = quoteIndex[j].fileOffset;
    quoteIndex[j].fileOffset = tmp;
  }

  // Write the shuffled order to a file, one number per line.
  inkplate.sdFat.remove("shuffle.txt");
  File f = inkplate.sdFat.open("shuffle.txt", O_WRONLY | O_CREAT);
  if (!f) return;

  for (int i = 0; i < total; i++)
  {
    f.print((int)quoteIndex[i].fileOffset);
    f.print('\n');
  }

  f.close();
}

// Reads the quote index at a given position from the shuffle file.
// For example, position 0 gives the first quote in the shuffled order.
int readShuffleEntry(int position)
{
  File f = inkplate.sdFat.open("shuffle.txt", O_RDONLY);
  if (!f) return -1;

  int currentLine = 0;
  int result = -1;

  // Read lines until we reach the one we want.
  while (f.available())
  {
    String line = f.readStringUntil('\n');
    if (currentLine == position)
    {
      line.trim();
      result = line.toInt();
      break;
    }
    currentLine++;
  }

  f.close();
  return result;
}

// ============================================================
// WAKE ALARM
// Sets the RTC alarm so the device wakes itself up.
// ============================================================

void configureWakeAlarm()
{
  // The Inkplate alarm function takes:
  // enableAlarm(date, hours, minutes, seconds, alarm, mask)

  if (WAKE_INTERVAL_MINUTES <= 1)
  {
    // Wake every minute. We mask out the date, hours, and minutes,
    // so the alarm fires whenever the seconds reach 0.
    inkplate.rtc.enableAlarm(0, 0, 0, 0, RTC_ALARM_A,
                             RTC_ALARMMASK_DATEWEEKDAY |
                             RTC_ALARMMASK_HOURS |
                             RTC_ALARMMASK_MINUTES);
  }
  else
  {
    // Work out what time it will be after the interval has passed.
    uint8_t h, m, s;
    uint32_t ss;
    inkplate.rtc.getTime(&h, &m, &s, &ss, NULL, NULL);

    uint32_t totalMinutes = (uint32_t)h * 60 + (uint32_t)m + WAKE_INTERVAL_MINUTES;
    uint8_t targetH = (totalMinutes / 60) % 24;
    uint8_t targetM = totalMinutes % 60;

    // Set the alarm for that specific hour and minute.
    inkplate.rtc.enableAlarm(0, targetH, targetM, 0, RTC_ALARM_A,
                             RTC_ALARMMASK_DATEWEEKDAY);
  }

  inkplate.rtc.enableAlarmInterrupt(NULL);
}

// ============================================================
// DRAW THE QUOTE PAGE
// Puts the quote, author, and timeline on screen.
// ============================================================

void drawPage(const char *quoteText, const char *authorText,
              uint16_t quoteYear)
{
  inkplate.clearDisplay();

  // Work out the available space for the quote text.
  int16_t quoteMaxWidth = PAGE_WIDTH - LEFT_MARGIN - RIGHT_MARGIN;
  int16_t maxBottomY    = PAGE_HEIGHT - BOTTOM_MARGIN - TIMELINE_HEIGHT;

  // Draw the quote text with word wrapping.
  inkplate.setFont(&PublicSansMedium25pt7b);
  inkplate.setTextSize(1);

  bool truncated = false;
  int16_t endY = drawWrappedText(
    quoteText,
    LEFT_MARGIN,
    TOP_QUOTE_Y,
    quoteMaxWidth,
    QUOTE_LINE_HEIGHT,
    maxBottomY,
    &truncated
  );

  // If the quote was too long to fit, add "..." at the end.
  if (truncated)
  {
    inkplate.setFont(&PublicSansMedium25pt7b);
    inkplate.setTextSize(1);
    int16_t x1, y1; uint16_t w, h;
    inkplate.getTextBounds("...", 0, 0, &x1, &y1, &w, &h);
    inkplate.setCursor(PAGE_WIDTH - RIGHT_MARGIN - w, endY - QUOTE_LINE_HEIGHT);
    inkplate.print("...");
  }

  // Draw the author name below the quote.
  int16_t nameY = endY + AUTHOR_GAP;
  if (nameY + AUTHOR_LINE_HEIGHT > maxBottomY)
    nameY = maxBottomY - AUTHOR_LINE_HEIGHT;

  inkplate.setFont(&PublicSans_Bold18pt7b);
  inkplate.setTextSize(1);

  bool authorTrunc = false;
  drawWrappedText(
    authorText,
    LEFT_MARGIN,
    nameY,
    quoteMaxWidth,
    AUTHOR_LINE_HEIGHT,
    maxBottomY,
    &authorTrunc
  );

  // Draw the year timeline at the bottom.
  drawTimeline(quoteYear);

  // Push everything to the e-ink screen.
  inkplate.display();
}

// ============================================================
// CALIBRATION MODE
// Shows a fixed quote for testing the layout.
// ============================================================

void drawCalibrationQuote()
{
  const char *calQuote =
    "Don't be too quick to draw conclusions from what happens to you; "
    "simply let it happen. Otherwise it will be too easy for you to look "
    "with blame... at your past, which naturally has a share with "
    "everything that now meets you.";
  const char *calAuthor = "Letters To A Young Poet, Rainer Maria Rilke";

  drawPage(calQuote, calAuthor, 1908);
}

// ============================================================
// DRAW THE YEAR TIMELINE
// A horizontal line with tick marks for each year and a triangle
// pointing to the year of the current quote.
// ============================================================

void drawTimeline(uint16_t quoteYear)
{
  // Where the timeline sits on screen.
  const int16_t TL_LEFT  = LEFT_MARGIN;
  const int16_t TL_RIGHT = PAGE_WIDTH - RIGHT_MARGIN;
  const int16_t TL_Y     = PAGE_HEIGHT - BOTTOM_MARGIN - 40;

  // Sizes for the tick marks, triangle, and line thickness.
  const int16_t TICK_H   = 20;    // How far down the ticks extend
  const int16_t TRI_H    = 18;    // Height of the triangle marker
  const int16_t TRI_W    = 12;    // Half-width of the triangle
  const int16_t TRI_GAP  = 10;    // Gap between ticks and triangle
  const int16_t LINE_W   = 3;     // Thickness of lines

  int16_t tlWidth  = TL_RIGHT - TL_LEFT;
  int     numYears = TIMELINE_END_YEAR - TIMELINE_START_YEAR;

  // Draw the horizontal baseline (3 pixels thick).
  for (int i = 0; i < LINE_W; i++)
  {
    inkplate.drawFastHLine(TL_LEFT, TL_Y + i, tlWidth, BLACK);
  }

  // Draw tick marks hanging down from the baseline.
  // One tick per year (e.g., 1982-2000 = 19 ticks).
  for (int i = 0; i <= numYears; i++)
  {
    int16_t tx = TL_LEFT + (int32_t)i * tlWidth / numYears;
    for (int j = 0; j < LINE_W; j++)
    {
      inkplate.drawFastVLine(tx + j - LINE_W / 2, TL_Y, TICK_H, BLACK);
    }
  }

  // Year labels above the line.
  inkplate.setFont(&DMMonoRegular15pt7b);
  inkplate.setTextSize(1);

  int16_t x1, y1;
  uint16_t w, h;
  char buf[6];

  int16_t labelY = TL_Y - 8;

  // Start year (left side).
  snprintf(buf, sizeof(buf), "%d", TIMELINE_START_YEAR);
  inkplate.getTextBounds(buf, 0, 0, &x1, &y1, &w, &h);
  inkplate.setCursor(TL_LEFT, labelY);
  inkplate.print(buf);
  int16_t startLabelRight = TL_LEFT + (int16_t)w;

  // End year (right side).
  snprintf(buf, sizeof(buf), "%d", TIMELINE_END_YEAR);
  inkplate.getTextBounds(buf, 0, 0, &x1, &y1, &w, &h);
  int16_t endLabelLeft = TL_RIGHT - (int16_t)w;
  inkplate.setCursor(endLabelLeft, labelY);
  inkplate.print(buf);

  // Triangle marker pointing up at the current quote's year.
  if (quoteYear >= TIMELINE_START_YEAR && quoteYear <= TIMELINE_END_YEAR)
  {
    // Work out the x position for this year.
    int16_t mx = TL_LEFT
               + (int32_t)(quoteYear - TIMELINE_START_YEAR) * tlWidth / numYears;

    // Draw the triangle below the tick marks.
    int16_t triTop    = TL_Y + TICK_H + TRI_GAP;
    int16_t triBottom = triTop + TRI_H;
    inkplate.fillTriangle(
      mx - TRI_W, triBottom,     // Bottom-left corner
      mx + TRI_W, triBottom,     // Bottom-right corner
      mx,         triTop,        // Top point (pointing up)
      BLACK
    );

    // Show the year number above the timeline, but only if it
    // won't overlap with the start or end year labels.
    snprintf(buf, sizeof(buf), "%d", quoteYear);
    inkplate.getTextBounds(buf, 0, 0, &x1, &y1, &w, &h);
    int16_t markerLabelX = mx - (int16_t)w / 2;

    bool overlapsStart = (markerLabelX < startLabelRight + 12);
    bool overlapsEnd   = (markerLabelX + (int16_t)w > endLabelLeft - 12);

    if (!overlapsStart && !overlapsEnd)
    {
      inkplate.setCursor(markerLabelX, labelY);
      inkplate.print(buf);
    }
  }
}

// ============================================================
// BUILD THE FULL QUOTE INDEX
// Reads the entire CSV file and records where each quote starts.
// Only runs on first boot or when the CSV file changes.
// ============================================================

bool buildFullIndex(const char *filename)
{
  File file = inkplate.sdFat.open(filename, O_RDONLY);
  if (!file) return false;

  // Some text editors add an invisible marker (BOM) at the start
  // of the file. If it's there, skip past it.
  uint32_t filePos = 0;
  if (file.available() >= 3)
  {
    uint8_t bom[3];
    file.read(bom, 3);
    if (bom[0] == 0xEF && bom[1] == 0xBB && bom[2] == 0xBF)
    {
      filePos = 3;
    }
    else
    {
      file.seek(0);
      filePos = 0;
    }
  }

  quoteCount = 0;

  // Read through the file line by line.
  while (file.available() && quoteCount < MAX_QUOTES)
  {
    uint32_t lineStart = filePos;
    String line = file.readStringUntil('\n');

    // The +1 accounts for the newline character that was consumed.
    uint16_t bytesConsumed = line.length() + 1;
    filePos += bytesConsumed;

    line.trim();
    if (line.length() == 0 || line.charAt(0) == '#') continue;

    // Parse just enough to get the year.
    String quote, author, yearStr;
    parseCSVLine(line, quote, author, yearStr);

    // Store this quote's position in the index.
    quoteIndex[quoteCount].year       = (uint16_t)yearStr.toInt();
    quoteIndex[quoteCount].fileOffset = lineStart;
    quoteIndex[quoteCount].lineLength = line.length();
    quoteCount++;
  }

  file.close();
  return (quoteCount > 0);
}

// ============================================================
// READ ONE QUOTE BY ITS FILE POSITION
// Jumps straight to the right spot in the CSV and reads the line.
// ============================================================

bool readQuoteByOffset(uint32_t offset, uint16_t len,
                       String &outQuote, String &outAuthor,
                       uint16_t &outYear)
{
  File file = inkplate.sdFat.open("quotes.csv", O_RDONLY);
  if (!file) return false;

  // Jump to the right position and read the whole line.
  file.seek(offset);
  String line = file.readStringUntil('\n');
  file.close();

  line.trim();

  // Split the line into quote, author, and year.
  String quote, author, yearStr;
  parseCSVLine(line, quote, author, yearStr);

  outQuote  = quote;
  outAuthor = author;
  outYear   = (uint16_t)yearStr.toInt();
  return (quote.length() > 0);
}

// ============================================================
// CSV LINE PARSER
// Splits a line like: "Some quote text",Author Name,1986
// into its three parts: quote, author, and year.
//
// Handles:
//   - Quoted fields (text inside double quotes)
//   - Commas inside quoted fields
//   - Escaped quotes ("" becomes a single ")
//   - BOM bytes at the start of the line
//   - Curly/smart quotes (removed automatically)
// ============================================================

void parseCSVLine(const String &line,
                  String &quote, String &author, String &yearStr)
{
  int field = 0;
  bool inQuotes = false;
  unsigned int startIdx = 0;

  quote = ""; author = ""; yearStr = "";

  // Skip BOM bytes if they're at the start of this line.
  if (line.length() >= 3 &&
      (uint8_t)line.charAt(0) == 0xEF &&
      (uint8_t)line.charAt(1) == 0xBB &&
      (uint8_t)line.charAt(2) == 0xBF)
  {
    startIdx = 3;
  }

  for (unsigned int i = startIdx; i < line.length(); i++)
  {
    char c = line.charAt(i);

    if (c == '"')
    {
      // Two double quotes in a row ("") means a literal quote mark.
      if (inQuotes && i + 1 < line.length() && line.charAt(i + 1) == '"')
      {
        switch (field)
        {
          case 0: quote   += '"'; break;
          case 1: author  += '"'; break;
          case 2: yearStr += '"'; break;
        }
        i++;  // Skip the second quote mark.
      }
      else
      {
        // A single quote mark opens or closes a quoted field.
        inQuotes = !inQuotes;
      }
    }
    else if (c == ',' && !inQuotes)
    {
      // A comma outside of quotes means we're moving to the next field.
      field++;
    }
    else
    {
      // Regular character, add it to the current field.
      switch (field)
      {
        case 0: quote   += c; break;
        case 1: author  += c; break;
        case 2: yearStr += c; break;
      }
    }
  }

  // Tidy up whitespace.
  quote.trim();
  author.trim();
  yearStr.trim();

  // Remove curly/smart quotes that some word processors add.
  quote.replace("\xE2\x80\x9C", "");
  quote.replace("\xE2\x80\x9D", "");
  author.replace("\xE2\x80\x9C", "");
  author.replace("\xE2\x80\x9D", "");
}

// ============================================================
// WORD WRAPPING
// Draws text on screen, breaking it into lines that fit within
// the given width. If the text is too long for the available
// space, it stops and sets a flag so "..." can be added.
// ============================================================

int16_t drawWrappedText(const char *text,
                        int16_t x, int16_t y,
                        int16_t maxWidth, int16_t lineHeight,
                        int16_t maxBottomY,
                        bool *truncatedOut)
{
  char line[512];       // The current line being built
  char word[64];        // The current word being read
  int  lineLen   = 0;
  bool truncated = false;

  line[0] = '\0';

  const char *p = text;
  while (*p != '\0')
  {
    // Check if there's room for another line.
    if (y + lineHeight > maxBottomY) { truncated = true; break; }

    // Skip any spaces between words.
    while (*p == ' ') p++;
    if (*p == '\0') break;

    // Read the next word (up to 63 characters).
    int wLen = 0;
    while (*p != ' ' && *p != '\0' && wLen < (int)sizeof(word) - 1)
      word[wLen++] = *p++;
    word[wLen] = '\0';

    // Try adding this word to the current line.
    char candidate[512];
    if (lineLen == 0)
      snprintf(candidate, sizeof(candidate), "%s", word);
    else
      snprintf(candidate, sizeof(candidate), "%s %s", line, word);

    // Measure how wide the line would be with this word added.
    int16_t x1, y1;
    uint16_t w, h;
    inkplate.getTextBounds(candidate, x, y, &x1, &y1, &w, &h);

    if ((int16_t)w <= maxWidth)
    {
      // It fits. Keep building this line.
      snprintf(line, sizeof(line), "%s", candidate);
      lineLen = strlen(line);
    }
    else
    {
      // It doesn't fit. Print the current line and start a new one.
      inkplate.setCursor(x, y);
      inkplate.print(line);
      y += lineHeight;

      snprintf(line, sizeof(line), "%s", word);
      lineLen = strlen(line);
    }
  }

  // Print whatever's left in the last line.
  if (!truncated && lineLen > 0 && y + lineHeight <= maxBottomY)
  {
    inkplate.setCursor(x, y);
    inkplate.print(line);
    y += lineHeight;
  }

  if (truncatedOut) *truncatedOut = truncated;
  return y;
}

// ============================================================
// DEEP SLEEP
// Turns off all peripherals and puts the chip into its lowest
// power state. It will wake up when the RTC alarm fires.
// ============================================================

void deepSleep()
{
  inkplate.peripheralState(INKPLATE_PERIPHERAL_ALL, false);
  HAL_PWREx_EnterSTANDBYMode(PWR_D3_DOMAIN);
  HAL_PWREx_EnterSTANDBYMode(PWR_D2_DOMAIN);
  HAL_PWREx_EnterSTANDBYMode(PWR_D1_DOMAIN);
}
