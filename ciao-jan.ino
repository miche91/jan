#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <SPI.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <time.h>
#include <math.h>

// KMR-1.8 SPI on the ESP32-C3 Super Mini. USB at the top.
// Display: SCK 4 (left 4th), RESET 3 (left 5th), SDA 6 (right 2nd),
// CS 7 (right 3rd), A0 10 (right 6th). VCC to 5V, GND to G, LED to 3.3.
// Buzzer between hole 0 and G. Beep only after the boot screen.
#define TFT_SCK  4
#define TFT_MOSI 6
#define TFT_CS   7
#define TFT_DC   10
#define TFT_RST  3
#define BUZZER_PIN 0

#define WIFI_SSID "Tesla Guest"
#define WIFI_PASS "abcd123456"

// Italy. Change the string if the board is used somewhere else.
#define TZ_ROME "CET-1CEST,M3.5.0,M10.5.0/3"

// Must match the single line in version.txt of the bin you publish.
#define FW_VERSION "1.1.34"
#define VERSION_URL "https://raw.githubusercontent.com/miche91/jan/refs/heads/release/version.txt"
#define FIRMWARE_URL "https://raw.githubusercontent.com/miche91/jan/refs/heads/release/firmware.bin"
#define OTA_INTERVAL_MS (3UL * 60UL * 60UL * 1000UL)
#define DATA_INTERVAL_MS (15UL * 60UL * 1000UL)
#define MANNHEIM_URL "http://api.open-meteo.com/v1/forecast?latitude=49.4875&longitude=8.466&current=weather_code,temperature_2m&daily=sunrise,sunset&forecast_days=1&timezone=Europe%2FBerlin"
#define MANNHEIM_URL_HTTPS "https://api.open-meteo.com/v1/forecast?latitude=49.4875&longitude=8.466&current=weather_code,temperature_2m&daily=sunrise,sunset&forecast_days=1&timezone=Europe%2FBerlin"
#define TSLA_URL "https://query1.finance.yahoo.com/v8/finance/chart/TSLA?interval=1d&range=1d"

Adafruit_ST7735 tft(TFT_CS, TFT_DC, TFT_RST);

char lastClock[9] = "";
uint32_t lastOtaCheck = 0;
uint32_t lastDataFetch = 0;
bool clockRunning = false;
bool otaScreen = false;
bool leftClock = false;
int shownHour = -1;

enum WxKind { WX_NONE, WX_CLEAR, WX_PARTLY, WX_CLOUD, WX_FOG, WX_RAIN, WX_SNOW, WX_STORM };
WxKind wxKind = WX_NONE;
float wxTemp = 0;
bool wxOk = false;
float tslaPrice = 0;
float tslaPct = 0;
bool tslaOk = false;
char sunLine[20] = "";
bool sunOk = false;

void drawCentered(const char *text, int16_t y, uint8_t size, uint16_t color) {
  tft.setTextSize(size);
  tft.setTextColor(color);
  int16_t x = (tft.width() - (int16_t)strlen(text) * 6 * size) / 2;
  if (x < 0) x = 0;
  tft.setCursor(x, y);
  tft.print(text);
}

// Writes the sentence on as many centered lines as the screen width needs.
int16_t drawWrapped(const char *text, int16_t y, uint8_t size, uint16_t color) {
  int16_t maxChars = tft.width() / (6 * size);
  if (maxChars < 1) maxChars = 1;
  const char *p = text;
  while (*p) {
    while (*p == ' ') p++;
    if (!*p) break;
    const char *start = p;
    const char *end = p;
    while (*p) {
      const char *word = p;
      while (*p && *p != ' ') p++;
      int len = (int)(p - start);
      if (len > maxChars && end == start) {
        end = start + maxChars;
        p = end;
        break;
      }
      if (len > maxChars) {
        p = word;
        break;
      }
      end = p;
      if (*p == ' ') p++;
    }
    char buf[40];
    int n = (int)(end - start);
    if (n > 39) n = 39;
    memcpy(buf, start, n);
    buf[n] = 0;
    drawCentered(buf, y, size, color);
    y += 8 * size + 3;
    p = end;
  }
  return y;
}

void biBip() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(BUZZER_PIN, 2500, 8);
  ledcWrite(BUZZER_PIN, 128);
  delay(90);
  ledcWrite(BUZZER_PIN, 0);
  delay(80);
  ledcWrite(BUZZER_PIN, 128);
  delay(90);
  ledcWrite(BUZZER_PIN, 0);
  ledcDetach(BUZZER_PIN);
#else
  ledcSetup(0, 2500, 8);
  ledcAttachPin(BUZZER_PIN, 0);
  ledcWrite(0, 128);
  delay(90);
  ledcWrite(0, 0);
  delay(80);
  ledcWrite(0, 128);
  delay(90);
  ledcWrite(0, 0);
  ledcDetachPin(BUZZER_PIN);
#endif
}

void showBooting() {
  tft.fillScreen(ST77XX_BLACK);
  int16_t y = drawWrapped("Booting...", 48, 2, ST77XX_WHITE);
  drawWrapped("Searching for an internet connection...", y + 12, 1, ST77XX_WHITE);
}

static const uint8_t TESLA_T[] PROGMEM = {
  0x00, 0x00, 0x1F, 0x80, 0x01, 0xF0, 0x00, 0x00,
  0x00, 0x1F, 0xFF, 0xC0, 0x07, 0xFF, 0xF0, 0x00,
  0x00, 0x3F, 0xFF, 0xE0, 0x07, 0xFF, 0xF8, 0x00,
  0x03, 0xFF, 0xFF, 0xF0, 0x1F, 0xFF, 0xFF, 0xC0,
  0x1F, 0xFF, 0xFF, 0xF8, 0x1F, 0xFF, 0xFF, 0xF8,
  0x7F, 0xFF, 0xFF, 0xF8, 0x3F, 0xFF, 0xFF, 0xFC,
  0xFF, 0xFF, 0xFF, 0xFC, 0x7F, 0xFF, 0xFF, 0xFE,
  0x7F, 0xFF, 0xFF, 0xFE, 0xFF, 0xFF, 0xFF, 0xFE,
  0x3F, 0xFE, 0x03, 0xFF, 0xFF, 0xC0, 0x7F, 0xF8,
  0x0F, 0xE0, 0x03, 0xFF, 0xFF, 0x80, 0x07, 0xF0,
  0x0F, 0xE0, 0x03, 0xFF, 0xFF, 0x80, 0x07, 0xF0,
  0x03, 0xC0, 0x03, 0xFF, 0xFF, 0x80, 0x07, 0xC0,
  0x00, 0xC0, 0x03, 0xFF, 0xFF, 0x80, 0x03, 0x00,
  0x00, 0x00, 0x01, 0xFF, 0xFF, 0x80, 0x00, 0x00,
  0x00, 0x00, 0x01, 0xFF, 0xFF, 0x80, 0x00, 0x00,
  0x00, 0x00, 0x01, 0xFF, 0xFF, 0x80, 0x00, 0x00,
  0x00, 0x00, 0x01, 0xFF, 0xFF, 0x80, 0x00, 0x00,
  0x00, 0x00, 0x01, 0xFF, 0xFF, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x01, 0xFF, 0xFF, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0xFF, 0xFE, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0xFF, 0xFE, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x7F, 0xFE, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x7F, 0xFE, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x7F, 0xFE, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x7F, 0xFE, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x7F, 0xFE, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x7F, 0xFC, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x3F, 0xFC, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x3F, 0xFC, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x3F, 0xF8, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x3F, 0xF8, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x1F, 0xF8, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x1F, 0xF8, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x1F, 0xF8, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x1F, 0xF8, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x1F, 0xF8, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x1F, 0xF0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x1F, 0xF0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x0F, 0xF0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x0F, 0xF0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x0F, 0xE0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x07, 0xE0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x07, 0xE0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x07, 0xE0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x07, 0xE0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x07, 0xE0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x07, 0xE0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x07, 0xC0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x03, 0xC0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x03, 0xC0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x03, 0xC0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x03, 0xC0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x03, 0xC0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x03, 0xC0, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x80, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x80, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x80, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x01, 0x80, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

void drawTeslaLogo(int cx, int top) {
  tft.drawBitmap(cx - 32, top, TESLA_T, 64, 62, ST77XX_WHITE);
}

const char *wifiFail = "No connection";

void showOffline() {
  tft.fillScreen(ST77XX_BLACK);
  drawWrapped("JAN, go to the office", 16, 2, ST77XX_WHITE);
  drawTeslaLogo(tft.width() / 2, 68);
  drawCentered(wifiFail, 148, 1, ST77XX_YELLOW);
}

void showSearching() {
  tft.fillScreen(ST77XX_BLACK);
  drawWrapped("Looking if a new firmware is available...", 56, 1, ST77XX_WHITE);
}

const char *greetingFor(int hour) {
  if (hour < 12) return "Good morning Jan";
  if (hour < 16) return "Good afternoon Jan";
  return "Good evening Jan";
}

void drawGreeting() {
  time_t t = time(nullptr);
  int hour = 8;
  if (t > 1700000000) {
    struct tm now;
    localtime_r(&t, &now);
    hour = now.tm_hour;
  }
  if (hour == shownHour) return;
  shownHour = hour;
  tft.fillRect(0, 0, tft.width(), 16, ST77XX_BLACK);
  drawCentered(greetingFor(hour), 2, 1, ST77XX_WHITE);
}

void drawSun(int cx, int cy) {
  tft.fillCircle(cx, cy, 7, ST77XX_YELLOW);
  for (int i = 0; i < 8; i++) {
    float a = i * 3.14159f / 4.0f;
    int x1 = cx + (int)(cos(a) * 10);
    int y1 = cy + (int)(sin(a) * 10);
    int x2 = cx + (int)(cos(a) * 14);
    int y2 = cy + (int)(sin(a) * 14);
    tft.drawLine(x1, y1, x2, y2, ST77XX_YELLOW);
  }
}

void drawCloud(int x, int y, uint16_t color) {
  tft.fillCircle(x + 8, y + 10, 6, color);
  tft.fillCircle(x + 16, y + 7, 8, color);
  tft.fillCircle(x + 25, y + 11, 6, color);
  tft.fillRect(x + 8, y + 12, 18, 6, color);
}

void drawWeatherIcon() {
  tft.fillRect(0, 16, 52, 46, ST77XX_BLACK);
  int x = 6;
  int y = 22;
  if (!wxOk) {
    tft.setTextSize(2);
    tft.setTextColor(ST77XX_WHITE);
    tft.setCursor(8, 30);
    tft.print("--");
    return;
  }
  if (wxKind == WX_CLEAR) drawSun(26, 36);
  else if (wxKind == WX_PARTLY) {
    drawSun(18, 30);
    drawCloud(14, 28, ST77XX_WHITE);
  } else if (wxKind == WX_FOG) {
    for (int i = 0; i < 4; i++) tft.drawFastHLine(8, 28 + i * 6, 36, ST77XX_WHITE);
  } else if (wxKind == WX_SNOW) {
    drawCloud(x, y, ST77XX_WHITE);
    tft.drawPixel(14, 46, ST77XX_WHITE);
    tft.drawPixel(22, 50, ST77XX_WHITE);
    tft.drawPixel(30, 46, ST77XX_WHITE);
    tft.drawPixel(18, 54, ST77XX_WHITE);
  } else if (wxKind == WX_STORM) {
    drawCloud(x, y, ST77XX_WHITE);
    tft.drawLine(22, 42, 16, 52, ST77XX_YELLOW);
    tft.drawLine(16, 52, 24, 52, ST77XX_YELLOW);
    tft.drawLine(24, 52, 18, 62, ST77XX_YELLOW);
  } else if (wxKind == WX_RAIN) {
    drawCloud(x, y, ST77XX_CYAN);
    tft.drawLine(14, 44, 11, 54, ST77XX_BLUE);
    tft.drawLine(22, 44, 19, 54, ST77XX_BLUE);
    tft.drawLine(30, 44, 27, 54, ST77XX_BLUE);
  } else {
    drawCloud(x, y, ST77XX_WHITE);
  }
}

const char *weatherName() {
  switch (wxKind) {
    case WX_CLEAR: return "Clear";
    case WX_PARTLY: return "Partly";
    case WX_CLOUD: return "Cloudy";
    case WX_FOG: return "Fog";
    case WX_RAIN: return "Rain";
    case WX_SNOW: return "Snow";
    case WX_STORM: return "Thunder";
    default: return "Mannheim";
  }
}

void drawWeatherText() {
  tft.fillRect(52, 16, tft.width() - 52, 46, ST77XX_BLACK);
  char temp[12];
  if (wxOk) snprintf(temp, sizeof(temp), "%.0f C", wxTemp);
  else snprintf(temp, sizeof(temp), "--");
  tft.setTextSize(2);
  tft.setTextColor(ST77XX_WHITE);
  tft.setCursor(56, 24);
  tft.print(temp);
  tft.setTextSize(1);
  tft.setCursor(56, 46);
  tft.print(weatherName());
}

void drawDaylight() {
  tft.fillRect(0, 96, tft.width(), 16, ST77XX_BLACK);
  if (!sunOk) return;
  drawCentered(sunLine, 100, 1, ST77XX_YELLOW);
}

void drawStock() {
  tft.fillRect(0, 122, tft.width(), 38, ST77XX_BLACK);
  tft.setTextSize(1);
  tft.setTextColor(ST77XX_WHITE);
  tft.setCursor(4, 124);
  tft.print("TSLA");
  char price[16];
  char pct[16];
  if (!tslaOk) {
    tft.setCursor(40, 124);
    tft.print("--");
    return;
  }
  snprintf(price, sizeof(price), "%.2f", tslaPrice);
  snprintf(pct, sizeof(pct), "%+.2f%%", tslaPct);
  tft.setTextSize(2);
  tft.setCursor(40, 122);
  tft.print(price);
  uint16_t pctColor = tslaPct > 0 ? ST77XX_GREEN : (tslaPct < 0 ? ST77XX_RED : ST77XX_WHITE);
  drawCentered(pct, 146, 1, pctColor);
}

void showNormal() {
  lastClock[0] = 0;
  shownHour = -1;
  leftClock = false;
  otaScreen = false;
  tft.fillScreen(ST77XX_BLACK);
  drawGreeting();
  drawWeatherIcon();
  drawWeatherText();
  drawDaylight();
  drawStock();
  clockRunning = true;
}

void showUpdateScreen(const char *version) {
  otaScreen = true;
  leftClock = true;
  tft.fillScreen(ST77XX_BLACK);
  drawCentered("Updating", 36, 2, ST77XX_WHITE);
  drawCentered(version, 64, 1, ST77XX_YELLOW);
  drawCentered("0%", 96, 2, ST77XX_CYAN);
}

void showClock(const struct tm *now) {
  char clock[9];
  char date[16];
  strftime(clock, sizeof(clock), "%H:%M:%S", now);
  strftime(date, sizeof(date), "%d %b %Y", now);
  if (strcmp(clock, lastClock) == 0) return;
  strncpy(lastClock, clock, sizeof(lastClock));
  tft.fillRect(0, 62, tft.width(), 32, ST77XX_BLACK);
  drawCentered(clock, 62, 2, ST77XX_CYAN);
  drawCentered(date, 82, 1, ST77XX_WHITE);
}

bool jsonNumber(const String &body, const char *key, float &out) {
  String pat = String("\"") + key + "\":";
  int from = 0;
  while (from < (int)body.length()) {
    int i = body.indexOf(pat, from);
    if (i < 0) return false;
    i += pat.length();
    while (i < (int)body.length() && (body[i] == ' ')) i++;
    if (i < (int)body.length() && body[i] != '"') {
      out = body.substring(i).toFloat();
      return true;
    }
    from = i + 1;
  }
  return false;
}

String httpsGet(const char *url) {
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setUserAgent("Mozilla/5.0");
  http.setTimeout(12000);
  bool secure = strncmp(url, "https://", 8) == 0;
  WiFiClient plain;
  WiFiClientSecure tls;
  bool begun;
  if (secure) {
    tls.setInsecure();
    begun = http.begin(tls, url);
  } else {
    begun = http.begin(plain, url);
  }
  if (!begun) return "";
  int code = http.GET();
  String body = code == 200 ? http.getString() : "";
  http.end();
  return body;
}

WxKind kindFromCode(int code) {
  if (code == 0) return WX_CLEAR;
  if (code <= 2) return WX_PARTLY;
  if (code == 3) return WX_CLOUD;
  if (code == 45 || code == 48) return WX_FOG;
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return WX_SNOW;
  if (code >= 95) return WX_STORM;
  if (code >= 51) return WX_RAIN;
  return WX_CLOUD;
}

bool clockAfterKey(const String &body, const char *key, char *hhmm) {
  String pat = String("\"") + key + "\":[\"";
  int i = body.indexOf(pat);
  if (i < 0) return false;
  i = body.indexOf('T', i);
  if (i < 0 || i + 5 >= (int)body.length()) return false;
  memcpy(hhmm, body.c_str() + i + 1, 5);
  hhmm[5] = 0;
  return true;
}

void fetchWeather() {
  String body = httpsGet(MANNHEIM_URL);
  if (body.length() == 0) body = httpsGet(MANNHEIM_URL_HTTPS);
  float code = -1;
  float temp = 0;
  if (jsonNumber(body, "weather_code", code) && jsonNumber(body, "temperature_2m", temp)) {
    wxKind = kindFromCode((int)code);
    wxTemp = temp;
    wxOk = true;
  }
  char rise[6];
  char set[6];
  if (clockAfterKey(body, "sunrise", rise) && clockAfterKey(body, "sunset", set)) {
    snprintf(sunLine, sizeof(sunLine), "Sun %s-%s", rise, set);
    sunOk = true;
  }
}

void fetchStock() {
  String body = httpsGet(TSLA_URL);
  float price = 0;
  float pct = 0;
  float prev = 0;
  if (!jsonNumber(body, "regularMarketPrice", price)) return;
  if (!jsonNumber(body, "regularMarketChangePercent", pct) && jsonNumber(body, "chartPreviousClose", prev) && prev != 0) {
    pct = (price - prev) / prev * 100.0f;
  }
  tslaPrice = price;
  tslaPct = pct;
  tslaOk = true;
}



void refreshData(bool force) {
  if (!wifiUp()) return;
  bool missing = !wxOk || !sunOk || !tslaOk;
  uint32_t wait = missing ? 20000 : DATA_INTERVAL_MS;
  if (!force && lastDataFetch != 0 && millis() - lastDataFetch < wait) return;
  lastDataFetch = millis();
  if (force || !wxOk || !sunOk) fetchWeather();
  if (force || !tslaOk) fetchStock();
  if (!clockRunning) return;
  drawWeatherIcon();
  drawWeatherText();
  drawDaylight();
  drawStock();
}

void onOtaProgress(int current, int total) {
  static int lastPct = -1;
  if (!otaScreen) return;
  int pct = total > 0 ? (current * 100) / total : 0;
  if (pct == lastPct) return;
  lastPct = pct;
  char buf[8];
  snprintf(buf, sizeof(buf), "%d%%", pct);
  tft.fillRect(0, 90, tft.width(), 28, ST77XX_BLACK);
  drawCentered(buf, 96, 2, ST77XX_CYAN);
}

String fetchRemoteVersion() {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setUserAgent("ciao-jan");
  http.setTimeout(15000);
  if (!http.begin(client, VERSION_URL)) return "";
  int code = http.GET();
  String body = code == 200 ? http.getString() : "";
  http.end();
  body.trim();
  int cut = body.indexOf('\r');
  if (cut < 0) cut = body.indexOf('\n');
  if (cut >= 0) body = body.substring(0, cut);
  body.trim();
  if (body.length() == 0 || body.length() > 32) return "";
  return body;
}

bool installUpdate(const String &remote) {
  showUpdateScreen(remote.c_str());
  WiFiClientSecure client;
  client.setInsecure();
  httpUpdate.rebootOnUpdate(true);
  httpUpdate.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  httpUpdate.onProgress(onOtaProgress);
  t_httpUpdate_return ret = httpUpdate.update(client, FIRMWARE_URL);
  otaScreen = false;
  if (ret == HTTP_UPDATE_OK) return true;
  String err = httpUpdate.getLastErrorString();
  err.trim();
  if (err.length() == 0) err = "Update failed";
  tft.fillRect(0, 88, tft.width(), 60, ST77XX_BLACK);
  drawWrapped(err.c_str(), 92, 1, ST77XX_RED);
  delay(4000);
  return false;
}

// On boot the search lines stay up for 5 seconds. Later checks stay quiet
// unless a new firmware is actually downloaded.
bool checkForUpdate(bool bootScreen) {
  lastOtaCheck = millis();
  if (!wifiUp()) return false;

  String remote;
  if (bootScreen) {
    uint32_t shown = millis();
    showSearching();
    remote = fetchRemoteVersion();
    while (millis() - shown < 5000) delay(20);
  } else {
    remote = fetchRemoteVersion();
  }

  if (remote.length() == 0 || remote == FW_VERSION) return false;
  return installUpdate(remote);
}

bool waitForTime() {
  for (int i = 0; i < 30; i++) {
    time_t t = time(nullptr);
    if (t > 1700000000) return true;
    delay(200);
  }
  return false;
}

bool haveIp() {
  IPAddress ip = WiFi.localIP();
  return (ip[0] | ip[1] | ip[2] | ip[3]) != 0;
}

// The ESP32 core records "connected" only on the got-IP event. The router can
// already list the board, and localIP() can already be set, while status is
// still idle or joining. A real address is enough.
bool wifiUp() {
  return haveIp();
}

void startWifi() {
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.mode(WIFI_STA);
  delay(100);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
}

bool waitWifi(uint32_t timeoutMs) {
  uint32_t start = millis();
  while (!wifiUp() && millis() - start < timeoutMs) delay(250);
  return wifiUp();
}

void goOnline() {
  checkForUpdate(true);
  configTzTime(TZ_ROME, "pool.ntp.org", "time.google.com");
  waitForTime();
  refreshData(true);
  showNormal();
}

void setup() {
  pinMode(TFT_CS, OUTPUT);
  digitalWrite(TFT_CS, HIGH);
  SPI.begin(TFT_SCK, -1, TFT_MOSI, TFT_CS);
  tft.initR(INITR_BLACKTAB);  // 128x160. If colors are wrong, try INITR_GREENTAB.
  tft.setRotation(0);
  showBooting();

  startWifi();
  if (waitWifi(45000)) {
    biBip();
    goOnline();
    return;
  }
  biBip();
  showOffline();
}

void loop() {
  if (!clockRunning) {
    if (wifiUp()) {
      goOnline();
      return;
    }
    delay(250);
    return;
  }
  if (!wifiUp()) {
    delay(1000);
    return;
  }
  if (millis() - lastOtaCheck >= OTA_INTERVAL_MS) {
    checkForUpdate(false);
    if (leftClock) showNormal();
  }
  drawGreeting();
  refreshData(false);
  time_t t = time(nullptr);
  if (t < 1700000000) {
    delay(200);
    return;
  }
  struct tm now;
  localtime_r(&t, &now);
  showClock(&now);
  delay(200);
}
