# ShelfLife

An e-ink literary quote display for the Inkplate 6 Motion. It shows a quote on screen, changes it on a timer, and sleeps in between to last for months on a single battery charge. A small timeline at the bottom shows when the quote was written.


## What it does

- Displays a quote, the author, and a year timeline on the e-ink screen.
- Changes the quote on a timer you set (every minute, twice a day, once a day, whatever you like).
- Can show quotes in order or shuffled randomly, with no repeats until every quote has been shown.
- Goes into deep sleep between updates to save battery.
- Shows a low battery warning and keeps checking until you charge it, then resumes on its own.
- Shows the battery percentage when you press the power button.


## What you need

- An Inkplate 6 Motion board.
- A microSD card.
- A USB-C cable for charging and uploading the code.
- The Arduino IDE with Inkplate Motion board support installed.


## Setting up the SD card

Put a file called `quotes.csv` on the SD card. No header row, just the quotes. Each line has three parts separated by commas: the quote, the author, and the year.

```
"Left home at 11pm. Nice and early.",Cornwall,1982
"The restaurant was tucked away down a side street.",France,1985
```

If your quote contains a comma, wrap the whole thing in double quotes (as shown above). If the quote itself contains double quote marks (like dialogue), double them up:

```
"She said ""hello"" and walked away.",Author Name,1936
```

Things to watch out for:
- Every line must have exactly three fields (quote, author, year).
- Don't include a header row.
- Make sure no quote is split across two lines.
- Avoid special characters like accented letters, bullet points, or pound signs, as the e-ink fonts might not be able to display them. Stick to plain ASCII where possible.
- If a text editor adds an invisible BOM marker at the start of the file, ShelfLife handles it automatically.


## Settings

Open `ShelfLife.ino` and look at the settings near the top of the file:

**WAKE_INTERVAL_MINUTES** - How often to change the quote. Set it to 1 for every minute (handy for testing), 720 for twice a day, or 1440 for once a day.

**RANDOM_MODE** - Set to 1 for random order (no repeats until every quote has been shown), or 0 to go through them in the order they appear in the CSV.

**CALIBRATION_MODE** - Set to 1 to show a fixed test quote without needing an SD card. Useful for checking the layout and fonts look right.

**LOW_BATTERY_VOLTAGE** - The voltage at which the device shows a low battery warning and stops updating. The default is 3.4V, which is about 12% remaining. You shouldn't need to change this.

**Timeline years** - Change `TIMELINE_START_YEAR` and `TIMELINE_END_YEAR` to match the range of years in your quotes.


## Files on the SD card

You provide:
- `quotes.csv` - your quotes.

The device creates these automatically (don't edit them):
- `index.txt` - remembers which quote was shown last and where it is in the file.
- `shuffle.txt` - the random order (only exists in random mode).
- `lowbatt.flag` - only exists while the battery is low. Deleted automatically when the battery recovers.


## Updating the quotes

Just replace `quotes.csv` on the SD card with your new file. ShelfLife detects the change automatically (by checking the file size) and rebuilds its index on the next wake. You don't need to delete any other files.

The only exception is if your new CSV happens to be the exact same file size as the old one. In that unlikely case, delete `index.txt` and `shuffle.txt` from the SD card to force a rebuild.


## Switching between random and sequential mode

Change `RANDOM_MODE` in the code and re-upload. You don't need to delete any files on the SD card. In sequential mode the shuffle file is simply ignored.

If you want sequential mode to start from the first quote (instead of picking up where random mode left off), delete `index.txt` from the SD card.


## Battery life

ShelfLife is designed to sleep as much as possible. At one update per day on a 1200mAh battery, the device itself draws so little that battery self-discharge (the battery slowly losing charge on its own) becomes the main factor. You can expect roughly 12-16 months before needing to charge.

At two updates per day, battery life is similar since the single extra wake is negligible.

At one update per minute (testing mode), expect roughly 2-3 weeks.


## Low battery behaviour

When the battery drops below 3.4V, ShelfLife:
1. Shows "Battery low. Please charge." on screen.
2. Wakes every minute to check the voltage (this uses very little power).
3. Once the battery is charged above 3.4V, it automatically resumes showing quotes.

You don't need to press the power button to restart it after charging. It recovers on its own.


## Solar charging

The Inkplate 6 Motion charges via USB-C. You can plug in a small 5V solar panel to keep the battery topped up indefinitely. Look for a panel rated 5V and at least 100mA. Even a tiny panel near a window will produce far more power than ShelfLife consumes.

Make sure the panel's open-circuit voltage doesn't exceed 6V, as the onboard charger can't handle more than that.


## Troubleshooting

**The first quote is missing its opening words.** Your CSV file probably has a BOM (byte order mark) added by your text editor. ShelfLife handles this automatically in the latest version. If you're on an older version, open the CSV in a plain text editor and save it as "UTF-8 without BOM".

**A quote shows garbled text.** Check that the line in the CSV isn't split across two lines. Also check for unmatched double quotes, which confuse the parser.

**The screen says "No quotes loaded from SD."** The SD card couldn't be read, or `quotes.csv` is missing or empty.

**The quote doesn't change.** Check that `WAKE_INTERVAL_MINUTES` is set to what you expect. For testing, set it to 1.

**Strange characters appear on screen.** The e-ink fonts only support basic ASCII. Replace accented characters, smart quotes, bullet points, and currency symbols with plain alternatives.
