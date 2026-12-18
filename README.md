This a desk clock for Jan. It runs on an ESP32-C3 Super Mini with a KMR-1.8 SPI display (ST7735, 128×160) and a buzzer on pin 0.

On boot it joins the Tesla Guest Wi-Fi. If that fails within 45 seconds it beeps, draws the Tesla logo, and shows "JAN, go to the office" plus "No connection". It stays on that screen and tries again when the network appears.

When Wi-Fi is up it beeps twice, then checks version.txt on the release branch of miche91/jan. The search screen stays up for 5 seconds. If the published version is newer than the one in the sketch (1.1.34), it downloads firmware.bin, shows the percent, and reboots. Later checks run every 3 hours and stay quiet unless an update is actually installed.

The clock then syncs the time for Italy (CET/CEST) and draws:

• "Good morning / afternoon / evening Jan", switching at 12:00 and 16:00
• Mannheim weather from Open-Meteo: icon, temperature, and a short label (Clear, Partly, Cloudy, Fog, Rain, Snow, Thunder)
• Today's sunrise and sunset
• The TSLA price and the day's percent change, green or red, from Yahoo Finance
• The time as HH:MM:SS and the date

Weather and the stock quote refresh every 15 minutes. If a fetch fails, that part of the screen shows -- and the board tries again after 20 seconds.
