#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DHT.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>

/* ===================== WIFI ===================== */
const char* WIFI_SSID = "PELOTO_C49A";
const char* WIFI_PASS = "FB389958C4E5D57761F9";

/* ===================== PINOUT ===================== */
#define TFT_BL     21
#define TOUCH_CS   33
#define TOUCH_IRQ  36
#define TOUCH_SCLK 25
#define TOUCH_MISO 39
#define TOUCH_MOSI 32
#define DHT_PIN    27
#define DHT_TYPE   DHT11

/* ===================== CONFIG ===================== */
#define TEMP_STEP 0.5f
#define TEMP_HYSTERESIS 0.5f
#define SENSOR_INTERVAL 2000
#define DISPLAY_INTERVAL 700
#define BACKLIGHT_PWM_CHANNEL 0
#define BACKLIGHT_PWM_FREQ 5000
#define BACKLIGHT_PWM_RESOLUTION 8
#define BACKLIGHT_BRIGHTNESS_ON 255
#define BACKLIGHT_BRIGHTNESS_DIM 10
#define BACKLIGHT_DIM_TIMEOUT 10000UL
#define BACKLIGHT_ACTIVE_LOW false
#define TOUCH_LONG_PRESS_MS 1200UL

/* ===================== CONTROL REMOTO ===================== */
const char* CONTROL_BASE_URL = "http://192.168.150.230";
uint8_t CONTROL_ID = 1;
#define CONTROL_TIMEOUT 5000
#define CONTROL_STATUS_INTERVAL 5000UL

/* ===================== METEO EXTERIOR ===================== */
// Cambia estas coordenadas por tu ubicacion.
const float WEATHER_LAT = 37.9922f;
const float WEATHER_LON = -1.1307f;
const char* WEATHER_TZ = "Europe%2FMadrid";
#define WEATHER_INTERVAL 1800000UL
#define WEATHER_TIMEOUT 5000

/* ===================== UI MODERNA ===================== */
#define C_BG        TFT_BLACK     // fondo negro real: mejor contraste en TFT
#define C_PANEL     0x10A2        // azul oscuro
#define C_PANEL2    0x18E3        // azul/gris oscuro
#define C_TEXT      TFT_WHITE
#define C_MUTED     0xC618        // gris claro visible
#define C_LINE      0x5ACB        // borde gris/azul más visible
#define C_BLUE      0x07FF        // cyan fuerte
#define C_CYAN      C_BLUE
#define C_GREEN     0x07E0        // verde fuerte
#define C_RED       0xF800        // rojo fuerte
#define C_YELLOW    0xFFE0        // amarillo fuerte
#define C_PURPLE    0xA81F
#define C_DARKBTN   0x0000



/* ===================== OBJETOS ===================== */
TFT_eSPI tft = TFT_eSPI();
SPIClass touchSPI = SPIClass();
XPT2046_Touchscreen touch(TOUCH_CS, TOUCH_IRQ);
DHT dht(DHT_PIN, DHT_TYPE);
WebServer server(80);
unsigned long lastUserActivity = 0;
bool backlightDimmed = false;
bool messageBacklightWake = false;
bool showMessage = false;
String tempMessage = "";
unsigned long messageStart = 0;
unsigned long messageDuration = 0;

/* ===================== BOTONES ===================== */
struct TouchButton {
  int x;
  int y;
  int w;
  int h;
  const char* label;
  uint16_t color;
};

TouchButton btnPowerOff = {34, 185, 252, 48, "ENCENDER", C_RED};
TouchButton btnPowerOn  = {10, 190, 72, 44, "OFF", C_RED};
TouchButton btnTempDn   = {92, 190, 54, 44, "-", C_BLUE};
TouchButton btnTempUp   = {156, 190, 54, 44, "+", C_BLUE};
TouchButton btnTimer    = {220, 190, 90, 44, "TIMER", C_PURPLE};

/* ===================== BACKLIGHT ===================== */
void writeBacklight(uint8_t brightness) {
  uint8_t duty = BACKLIGHT_ACTIVE_LOW ? 255 - brightness : brightness;
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(TFT_BL, duty);
#else
  ledcWrite(BACKLIGHT_PWM_CHANNEL, duty);
#endif
}

void setupBacklight() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(TFT_BL, BACKLIGHT_PWM_FREQ, BACKLIGHT_PWM_RESOLUTION);
#else
  ledcSetup(BACKLIGHT_PWM_CHANNEL, BACKLIGHT_PWM_FREQ, BACKLIGHT_PWM_RESOLUTION);
  ledcAttachPin(TFT_BL, BACKLIGHT_PWM_CHANNEL);
#endif
  writeBacklight(BACKLIGHT_BRIGHTNESS_ON);
  lastUserActivity = millis();
  backlightDimmed = false;
}

void wakeBacklight() {
  lastUserActivity = millis();
  if (!backlightDimmed) return;
  writeBacklight(BACKLIGHT_BRIGHTNESS_ON);
  backlightDimmed = false;
}

bool wakeBacklightIfDimmed() {
  if (!backlightDimmed) {
    lastUserActivity = millis();
    return false;
  }
  wakeBacklight();
  return true;
}

void handleBacklightTimeout() {
  if (showMessage) return;
  if (backlightDimmed) return;
  if (millis() - lastUserActivity < BACKLIGHT_DIM_TIMEOUT) return;
  writeBacklight(BACKLIGHT_BRIGHTNESS_DIM);
  backlightDimmed = true;
}

void wakeBacklightForMessage() {
  writeBacklight(BACKLIGHT_BRIGHTNESS_ON);
  backlightDimmed = false;
  messageBacklightWake = true;
}

/* ===================== ESTADO ===================== */
struct SystemState {
  bool powerOn;
  float currentTemp;
  float currentHum;
  float minTemp;
  uint8_t timerMinutes;
  unsigned long shutdownAt;
};

SystemState state;
bool tempValid = false;
bool tempLock = false;

struct WeatherState {
  bool valid;
  float outdoorTemp;
  float tempMinToday;
  float tempMaxToday;
  float precipProb;
  int weatherCode;
  unsigned long lastUpdate;
};

WeatherState weather;

struct RemoteStatus {
  bool valid;
  bool aireEncendido;
  bool rejillas[4];
  unsigned long lastUpdate;
};

RemoteStatus remoteStatus;

/* ===================== REDRAW CONTROL ===================== */
bool lastPowerOn = false;
float lastTemp = -999;
float lastHum = -999;
float lastMinTemp = -999;
uint16_t lastTimer = 9999;
bool lastWifi = false;
bool lastWeatherValid = false;
float lastOutdoorTemp = -999;
float lastWeatherMin = -999;
float lastWeatherMax = -999;
float lastPrecipProb = -999;
bool lastRemoteValid = false;
bool lastRemoteAire = false;
bool lastRejillas[4] = { false, false, false, false };
bool forceRedraw = true;

/* ===================== TIMERS ===================== */
unsigned long lastSensorRead = 0;
unsigned long lastDisplay = 0;
unsigned long lastTouch = 0;
unsigned long lastWeatherRead = 0;
unsigned long lastControlStatusRead = 0;

/* ===================== WIFI ===================== */
bool wifiConnected() { return WiFi.status() == WL_CONNECTED; }
String wifiIP() { return wifiConnected() ? WiFi.localIP().toString() : ""; }

/* ===================== CONTROL REMOTO ===================== */
String controlUrl(const char* action, bool withId) {
  String url = CONTROL_BASE_URL;
  url += "/";
  url += action;
  if (withId) {
    url += "?id=";
    url += String(CONTROL_ID);
  }
  return url;
}

bool controlResponseOk(const String& payload, const char* action) {
  int okPos = payload.indexOf("\"ok\"");
  if (okPos < 0) return false;
  okPos = payload.indexOf(":", okPos);
  if (okPos < 0) return false;
  okPos++;
  while (okPos < (int)payload.length() && payload[okPos] == ' ') okPos++;

  int actionPos = payload.indexOf("\"accion\"");
  if (actionPos < 0) return false;
  actionPos = payload.indexOf(":", actionPos);
  if (actionPos < 0) return false;
  actionPos++;
  while (actionPos < (int)payload.length() && payload[actionPos] == ' ') actionPos++;
  if (actionPos >= (int)payload.length() || payload[actionPos] != '"') return false;
  actionPos++;

  int actionEnd = payload.indexOf("\"", actionPos);
  if (actionEnd < 0) return false;

  return payload.substring(okPos).startsWith("true") &&
         payload.substring(actionPos, actionEnd) == action;
}

bool controlGet(const char* action, bool withId, String* payload) {
  if (!wifiConnected()) {
    Serial.println("CONTROL -> sin WiFi");
    return false;
  }

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(CONTROL_TIMEOUT);

  String url = controlUrl(action, withId);
  if (!http.begin(client, url)) {
    Serial.println("CONTROL -> no se pudo iniciar HTTP");
    return false;
  }

  int code = http.GET();
  if (payload != nullptr) {
    *payload = http.getString();
  }
  http.end();

  Serial.println("CONTROL -> " + url + " HTTP " + String(code));
  return code > 0 && code < 400;
}

bool sendControlCommand(const char* action, bool withId, const char* expectedAction) {
  String payload;
  bool httpOk = controlGet(action, withId, &payload);
  return httpOk && controlResponseOk(payload, expectedAction);
}

bool powerOnRemote() {
  return sendControlCommand("abrir", true, "abrir");
}

bool powerOffRemote() {
  return sendControlCommand("cerrar", true, "cerrar");
}

bool powerAllOffRemote() {
  return sendControlCommand("apagar", false, "apagar_todo");
}

bool extractJsonBool(const String& json, const char* key, bool& value) {
  String token = "\"" + String(key) + "\":";
  int pos = json.indexOf(token);
  if (pos < 0) return false;

  pos += token.length();
  while (pos < (int)json.length() && json[pos] == ' ') pos++;

  if (json.substring(pos).startsWith("true")) {
    value = true;
    return true;
  }
  if (json.substring(pos).startsWith("false")) {
    value = false;
    return true;
  }
  return false;
}

bool extractRejillas(const String& json, bool rejillas[4]) {
  String token = "\"rejillas\":";
  int pos = json.indexOf(token);
  if (pos < 0) return false;

  pos += token.length();
  while (pos < (int)json.length() && json[pos] == ' ') pos++;
  if (pos >= (int)json.length() || json[pos] != '[') return false;
  pos++;

  for (uint8_t i = 0; i < 4; i++) {
    while (pos < (int)json.length() && (json[pos] == ' ' || json[pos] == ',')) pos++;

    if (json.substring(pos).startsWith("true")) {
      rejillas[i] = true;
      pos += 4;
    } else if (json.substring(pos).startsWith("false")) {
      rejillas[i] = false;
      pos += 5;
    } else {
      return false;
    }
  }
  return true;
}

bool readControlStatus(bool force = false) {
  if (!force && lastControlStatusRead > 0 && millis() - lastControlStatusRead < CONTROL_STATUS_INTERVAL) return remoteStatus.valid;
  lastControlStatusRead = millis();

  String payload;
  if (!controlGet("estado", false, &payload)) {
    if (remoteStatus.valid) {
      remoteStatus.valid = false;
      forceRedraw = true;
    }
    return false;
  }

  bool aire = false;
  bool rejillas[4] = { false, false, false, false };
  if (!extractJsonBool(payload, "aireEncendido", aire)) {
    if (remoteStatus.valid) {
      remoteStatus.valid = false;
      forceRedraw = true;
    }
    return false;
  }
  if (!extractRejillas(payload, rejillas)) {
    if (remoteStatus.valid) {
      remoteStatus.valid = false;
      forceRedraw = true;
    }
    return false;
  }

  bool changed = !remoteStatus.valid || remoteStatus.aireEncendido != aire;
  for (uint8_t i = 0; i < 4; i++) {
    if (remoteStatus.rejillas[i] != rejillas[i]) changed = true;
  }

  remoteStatus.valid = true;
  remoteStatus.aireEncendido = aire;
  for (uint8_t i = 0; i < 4; i++) remoteStatus.rejillas[i] = rejillas[i];
  remoteStatus.lastUpdate = millis();

  if (CONTROL_ID >= 1 && CONTROL_ID <= 4) {
    bool localPower = remoteStatus.rejillas[CONTROL_ID - 1];
    if (state.powerOn != localPower) {
      state.powerOn = localPower;
      changed = true;
      if (!state.powerOn) {
        state.timerMinutes = 0;
        state.shutdownAt = 0;
        tempLock = false;
      }
    }
  }

  if (changed) forceRedraw = true;
  return true;
}

/* ===================== METEO EXTERIOR ===================== */
String weatherUrl() {
  String url = "https://api.open-meteo.com/v1/forecast?latitude=";
  url += String(WEATHER_LAT, 4);
  url += "&longitude=";
  url += String(WEATHER_LON, 4);
  url += "&current=temperature_2m,weather_code";
  url += "&daily=temperature_2m_max,temperature_2m_min,precipitation_probability_max";
  url += "&forecast_days=1&timezone=";
  url += WEATHER_TZ;
  return url;
}

bool extractJsonNumber(const String& json, const char* key, float& value) {
  String token = "\"" + String(key) + "\":";
  int searchFrom = 0;

  while (true) {
    int pos = json.indexOf(token, searchFrom);
    if (pos < 0) return false;

    pos += token.length();
    while (pos < (int)json.length() && (json[pos] == ' ' || json[pos] == '[')) pos++;

    bool numericStart = pos < (int)json.length() &&
      ((json[pos] >= '0' && json[pos] <= '9') || json[pos] == '-' || json[pos] == '+');
    if (!numericStart) {
      searchFrom = pos + 1;
      continue;
    }

    int end = pos;
    while (end < (int)json.length()) {
      char c = json[end];
      if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
        end++;
      } else {
        break;
      }
    }

    value = json.substring(pos, end).toFloat();
    return true;
  }
}

void readWeather() {
  if (!wifiConnected()) return;
  if (lastWeatherRead > 0 && millis() - lastWeatherRead < WEATHER_INTERVAL) return;
  lastWeatherRead = millis();

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setTimeout(WEATHER_TIMEOUT);
  if (!http.begin(client, weatherUrl())) return;

  int code = http.GET();
  if (code == HTTP_CODE_OK) {
    String payload = http.getString();
    float outdoor = 0;
    float maxToday = 0;
    float minToday = 0;
    float precip = 0;
    float wcode = 0;

    bool ok =
      extractJsonNumber(payload, "temperature_2m", outdoor) &&
      extractJsonNumber(payload, "temperature_2m_max", maxToday) &&
      extractJsonNumber(payload, "temperature_2m_min", minToday) &&
      extractJsonNumber(payload, "precipitation_probability_max", precip);

    if (extractJsonNumber(payload, "weather_code", wcode)) {
      weather.weatherCode = (int)wcode;
    }

    if (ok) {
      weather.valid = true;
      weather.outdoorTemp = outdoor;
      weather.tempMaxToday = maxToday;
      weather.tempMinToday = minToday;
      weather.precipProb = precip;
      weather.lastUpdate = millis();
      forceRedraw = true;
    }
  }

  http.end();
}

/* ===================== TIMER ===================== */
uint16_t timerRemainingMinutes() {
  if (state.shutdownAt == 0) return 0;
  if (millis() >= state.shutdownAt) return 0;
  unsigned long remainingMs = state.shutdownAt - millis();
  return (remainingMs + 59999) / 60000;
}

void recalcShutdown() {
  if (state.powerOn && state.timerMinutes > 0)
    state.shutdownAt = millis() + (unsigned long)state.timerMinutes * 60000UL;
  else
    state.shutdownAt = 0;
}

/* ===================== API ===================== */
String jsonStatus() {
  return "{"
    "\"power\":" + String(state.powerOn ? "true" : "false") + "," +
    "\"controlId\":" + String(CONTROL_ID) + "," +
    "\"remoteValid\":" + String(remoteStatus.valid ? "true" : "false") + "," +
    "\"remoteAireEncendido\":" + String(remoteStatus.aireEncendido ? "true" : "false") + "," +
    "\"remoteRejillas\":[" +
      String(remoteStatus.rejillas[0] ? "true" : "false") + "," +
      String(remoteStatus.rejillas[1] ? "true" : "false") + "," +
      String(remoteStatus.rejillas[2] ? "true" : "false") + "," +
      String(remoteStatus.rejillas[3] ? "true" : "false") + "]," +
    "\"temp\":" + String(state.currentTemp, 1) + "," +
    "\"hum\":" + String(state.currentHum, 0) + "," +
    "\"minTemp\":" + String(state.minTemp, 1) + "," +
    "\"timerRemaining\":" + String(timerRemainingMinutes()) + "," +
    "\"weatherValid\":" + String(weather.valid ? "true" : "false") + "," +
    "\"outdoorTemp\":" + String(weather.outdoorTemp, 1) + "," +
    "\"forecastMin\":" + String(weather.tempMinToday, 1) + "," +
    "\"forecastMax\":" + String(weather.tempMaxToday, 1) + "," +
    "\"precipProb\":" + String(weather.precipProb, 0) + "," +
    "\"weatherCode\":" + String(weather.weatherCode) +
  "}";
}

String jsonRemoteStatus() {
  return "{"
    "\"controlId\":" + String(CONTROL_ID) + "," +
    "\"valid\":" + String(remoteStatus.valid ? "true" : "false") + "," +
    "\"aireEncendido\":" + String(remoteStatus.aireEncendido ? "true" : "false") + "," +
    "\"rejillas\":[" +
      String(remoteStatus.rejillas[0] ? "true" : "false") + "," +
      String(remoteStatus.rejillas[1] ? "true" : "false") + "," +
      String(remoteStatus.rejillas[2] ? "true" : "false") + "," +
      String(remoteStatus.rejillas[3] ? "true" : "false") + "]" +
  "}";
}

void setupApi() {
  server.on("/status", HTTP_GET, []() { server.send(200, "application/json", jsonStatus()); });
  server.on("/control/estado", HTTP_GET, []() {
    bool ok = readControlStatus(true);
    server.send(ok ? 200 : 502, "application/json", jsonRemoteStatus());
  });
  server.on("/estado", HTTP_GET, []() {
    bool ok = readControlStatus(true);
    server.send(ok ? 200 : 502, "application/json", jsonRemoteStatus());
  });
  server.on("/power/on", HTTP_POST, []() {
    bool ok = powerOnRemote();
    state.powerOn = true; tempLock = false; recalcShutdown(); forceRedraw = true;
    server.send(ok ? 200 : 202, "text/plain", ok ? "ON" : "ON SENT");
  });
  server.on("/power/off", HTTP_POST, []() {
    bool ok = powerOffRemote();
    state.powerOn = false; state.timerMinutes = 0; state.shutdownAt = 0; tempLock = false; forceRedraw = true;
    server.send(ok ? 200 : 202, "text/plain", ok ? "OFF" : "OFF SENT");
  });
  server.on("/power/all/off", HTTP_POST, []() {
    bool ok = powerAllOffRemote();
    state.powerOn = false; state.timerMinutes = 0; state.shutdownAt = 0; tempLock = false; forceRedraw = true;
    readControlStatus(true);
    server.send(ok ? 200 : 202, "text/plain", ok ? "ALL OFF" : "ALL OFF SENT");
  });
  server.on("/apagar", HTTP_GET, []() {
    bool ok = powerAllOffRemote();
    state.powerOn = false; state.timerMinutes = 0; state.shutdownAt = 0; tempLock = false; forceRedraw = true;
    readControlStatus(true);
    server.send(ok ? 200 : 202, "text/plain", ok ? "ALL OFF" : "ALL OFF SENT");
  });
  server.on("/apagar", HTTP_POST, []() {
    bool ok = powerAllOffRemote();
    state.powerOn = false; state.timerMinutes = 0; state.shutdownAt = 0; tempLock = false; forceRedraw = true;
    readControlStatus(true);
    server.send(ok ? 200 : 202, "text/plain", ok ? "ALL OFF" : "ALL OFF SENT");
  });
  server.on("/temp/min", HTTP_POST, []() {
    if (!server.hasArg("value")) { server.send(400, "text/plain", "Missing value"); return; }
    state.minTemp = server.arg("value").toFloat();
    if (state.minTemp < 5.0f) state.minTemp = 5.0f;
    if (state.minTemp > 35.0f) state.minTemp = 35.0f;
    forceRedraw = true; server.send(200, "text/plain", "OK");
  });
  server.on("/timer", HTTP_POST, []() {
    if (!server.hasArg("min")) { server.send(400, "text/plain", "Missing min"); return; }
    int v = server.arg("min").toInt();
    if (v < 0) v = 0; if (v > 120) v = 120;
    state.timerMinutes = (uint8_t)v; recalcShutdown(); forceRedraw = true;
    server.send(200, "text/plain", "OK");
  });
  server.on("/message", HTTP_POST, []() {
    if (!server.hasArg("text")) { server.send(400, "text/plain", "Missing text"); return; }
    tempMessage = server.arg("text");
    int seconds = server.hasArg("seconds") ? server.arg("seconds").toInt() : 3;
    if (seconds <= 0) seconds = 3;
    showMessage = true; messageStart = millis(); messageDuration = seconds * 1000UL; forceRedraw = true;
    wakeBacklightForMessage();
    server.send(200, "text/plain", "OK");
  });
  server.on("/backlight", HTTP_GET, []() {
    if (!server.hasArg("value")) { server.send(400, "text/plain", "Missing value"); return; }
    int v = server.arg("value").toInt();
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    writeBacklight((uint8_t)v);
    backlightDimmed = v < BACKLIGHT_BRIGHTNESS_ON;
    lastUserActivity = millis();
    server.send(200, "text/plain", "BACKLIGHT " + String(v));
  });
  server.begin();
}

/* ===================== SENSOR ===================== */
void readSensor() {
  if (millis() - lastSensorRead < SENSOR_INTERVAL) return;
  lastSensorRead = millis();
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t)) { state.currentTemp = t; tempValid = true; }
  if (!isnan(h)) { state.currentHum = h; }
}

/* ===================== LOGICA ===================== */
void handleTemperatureLogic() {
  if (!state.powerOn || !tempValid) return;
  if (state.currentTemp <= state.minTemp && !tempLock) {
    powerOffRemote();
    state.powerOn = false; state.timerMinutes = 0; state.shutdownAt = 0;
    tempLock = true; forceRedraw = true;
  }
  if (state.currentTemp > state.minTemp + TEMP_HYSTERESIS) tempLock = false;
}

void handleTimerLogic() {
  if (state.shutdownAt > 0 && millis() >= state.shutdownAt) {
    powerOffRemote();
    state.powerOn = false; state.timerMinutes = 0; state.shutdownAt = 0;
    tempLock = false; forceRedraw = true;
  }
}

void showActionMessage(const char* text, bool onScreen);

/* ===================== TOUCH ===================== */
bool insideButton(int x, int y, TouchButton b) {
  return x >= b.x && x <= b.x + b.w && y >= b.y && y <= b.y + b.h;
}

bool waitForLongPress() {
  unsigned long start = millis();
  while (touch.touched()) {
    if (millis() - start >= TOUCH_LONG_PRESS_MS) return true;
    delay(20);
  }
  return false;
}

void waitTouchRelease() {
  unsigned long start = millis();
  while (touch.touched() && millis() - start < 1000UL) delay(20);
}

void triggerAllOff() {
  state.powerOn = false;
  state.timerMinutes = 0;
  state.shutdownAt = 0;
  tempLock = false;
  forceRedraw = true;
  showActionMessage("Apagando todo...", false);
  powerAllOffRemote();
  lastControlStatusRead = millis();
}

void handleTouch() {
  if (!touch.touched()) return;
  if (wakeBacklightIfDimmed()) return;
  if (millis() - lastTouch < 250) return;
  lastTouch = millis();

  TS_Point p = touch.getPoint();
  int x = map(p.x, 200, 3700, 0, tft.width());
  int y = map(p.y, 240, 3800, 0, tft.height());
  x = constrain(x, 0, tft.width() - 1);
  y = constrain(y, 0, tft.height() - 1);

  if (!state.powerOn) {
    if (insideButton(x, y, btnPowerOff)) {
      if (waitForLongPress()) {
        triggerAllOff();
        waitTouchRelease();
        return;
      }

      state.powerOn = true; tempLock = false; recalcShutdown(); forceRedraw = true;
      showActionMessage("Encendiendo...", true);
      powerOnRemote();
      lastControlStatusRead = millis();
    }
    return;
  }

  if (insideButton(x, y, btnPowerOn)) {
    if (waitForLongPress()) {
      triggerAllOff();
      waitTouchRelease();
      return;
    }

    state.powerOn = false; state.timerMinutes = 0; state.shutdownAt = 0; tempLock = false; forceRedraw = true;
    showActionMessage("Apagando...", false);
    powerOffRemote();
    lastControlStatusRead = millis();
  } else if (insideButton(x, y, btnTempUp)) {
    state.minTemp += TEMP_STEP; if (state.minTemp > 35.0f) state.minTemp = 35.0f; forceRedraw = true;
  } else if (insideButton(x, y, btnTempDn)) {
    state.minTemp -= TEMP_STEP; if (state.minTemp < 5.0f) state.minTemp = 5.0f; forceRedraw = true;
  } else if (insideButton(x, y, btnTimer)) {
    state.timerMinutes += 15; if (state.timerMinutes > 120) state.timerMinutes = 0; recalcShutdown(); forceRedraw = true;
  }
}

/* ===================== UI HELPERS ===================== */
void drawBackground() {
  tft.fillScreen(C_BG);

  // Barra lateral sutil, pero siempre oscura. No usar fondos claros en este TFT.
  for (int i = 0; i < 1; i++) {
    uint16_t c = tft.color565(0, 4 + i, 10 + i * 2);
    tft.drawFastVLine(i, 0, 240, c);
  }
}

void drawHeader(const char* title, bool on) {
  uint16_t color = on ? C_GREEN : C_RED;
  tft.fillRoundRect(10, 8, 176, 28, 12, C_PANEL2);
  tft.drawRoundRect(10, 8, 176, 28, 12, C_LINE);
  tft.fillCircle(25, 22, 7, color);
  if (!on) {
    tft.drawLine(25, 13, 25, 22, C_BG);
  }
  tft.setTextColor(C_TEXT, C_PANEL2);
  tft.setTextDatum(ML_DATUM);
  tft.setTextFont(2);
  tft.drawString(title, 43, 22);
  tft.setTextDatum(MR_DATUM);
  tft.setTextFont(1);
  tft.setTextColor(C_YELLOW, C_PANEL2);
  tft.drawString("ID " + String(CONTROL_ID), 178, 22);
  tft.setTextDatum(TL_DATUM);
}

void drawButton(TouchButton b) {
  tft.fillRoundRect(b.x + 2, b.y + 2, b.w, b.h, 8, TFT_BLACK);
  tft.fillRoundRect(b.x, b.y, b.w, b.h, 8, C_DARKBTN);
  tft.drawRoundRect(b.x, b.y, b.w, b.h, 8, b.color);
  tft.drawRoundRect(b.x + 1, b.y + 1, b.w - 2, b.h - 2, 8, b.color);

  tft.setTextColor(C_TEXT, C_DARKBTN);
  tft.setTextDatum(MC_DATUM);
  tft.setTextFont(2);

  bool powerBtn = (String(b.label) == "OFF" || String(b.label) == "ENCENDER");
  int textX = b.x + b.w / 2;

  if (powerBtn && b.w >= 90) {
    tft.drawCircle(b.x + 28, b.y + b.h / 2, 8, b.color);
    tft.drawLine(b.x + 28, b.y + b.h / 2 - 10, b.x + 28, b.y + b.h / 2 - 2, b.color);
    textX += 14;
  }

  tft.drawString(b.label, textX, b.y + b.h / 2);
  tft.setTextDatum(TL_DATUM);
}

void drawTimerButton() {
  drawButton(btnTimer);

  uint16_t rem = timerRemainingMinutes();
  if (rem == 0) return;

  tft.fillRoundRect(btnTimer.x + 8, btnTimer.y + 8, btnTimer.w - 16, btnTimer.h - 16, 6, C_DARKBTN);
  tft.setTextColor(C_TEXT, C_DARKBTN);
  tft.setTextDatum(MC_DATUM);
  tft.setTextFont(2);
  tft.drawString(String(rem) + "m", btnTimer.x + btnTimer.w / 2, btnTimer.y + btnTimer.h / 2);
  tft.setTextDatum(TL_DATUM);
}

enum CardIcon {
  ICON_NONE,
  ICON_TEMP,
  ICON_HUM,
  ICON_TIMER,
  ICON_POWER,
  ICON_WIFI
};

void iconTemp(int x, int y, uint16_t color) {
  tft.drawRoundRect(x + 4, y, 8, 22, 4, color);
  tft.fillCircle(x + 8, y + 26, 7, color);
  tft.fillRect(x + 6, y + 8, 4, 16, color);
}

void iconHumidity(int x, int y, uint16_t color) {
  tft.fillCircle(x + 10, y + 10, 6, color);
  tft.fillTriangle(x + 10, y, x, y + 16, x + 20, y + 16, color);
}

void iconTimer(int x, int y, uint16_t color) {
  tft.drawCircle(x + 12, y + 12, 12, color);
  tft.drawLine(x + 12, y + 12, x + 12, y + 5, color);
  tft.drawLine(x + 12, y + 12, x + 18, y + 12, color);
  tft.fillRect(x + 8, y - 4, 8, 4, color);
}

void iconPower(int x, int y, uint16_t color) {
  tft.drawCircle(x + 12, y + 12, 10, color);
  tft.drawLine(x + 12, y - 2, x + 12, y + 12, color);
}

void iconWifi(int x, int y, uint16_t color) {
  tft.drawArc(x + 12, y + 12, 12, 10, 210, 330, color, C_BG);
  tft.drawArc(x + 12, y + 12, 8, 6, 220, 320, color, C_BG);
  tft.drawArc(x + 12, y + 12, 4, 2, 230, 310, color, C_BG);
  tft.fillCircle(x + 12, y + 18, 2, color);
}

void drawIcon(uint8_t icon, int x, int y, uint16_t color) {
  switch(icon) {
    case ICON_TEMP:
      iconTemp(x, y, color);
      break;

    case ICON_HUM:
      iconHumidity(x, y, color);
      break;

    case ICON_TIMER:
      iconTimer(x, y, color);
      break;

    case ICON_POWER:
      iconPower(x, y, color);
      break;

    case ICON_WIFI:
      iconWifi(x, y, color);
      break;
  }
}

void drawCard(int x, int y, int w, int h,
              const char* label,
              String value,
              uint16_t accent,
              uint8_t icon) {
  tft.fillRoundRect(x + 2, y + 2, w, h, 8, TFT_BLACK);
  tft.fillRoundRect(x, y, w, h, 8, C_PANEL);
  tft.drawRoundRect(x, y, w, h, 8, C_LINE);
  drawIcon(icon, x + 8, y + 12, accent);

  tft.setTextColor(C_MUTED, C_PANEL);
  tft.setTextFont(1);
  tft.setTextDatum(TL_DATUM);
  tft.drawString(label, x + 42, y + 8);

  tft.setTextColor(C_TEXT, C_PANEL);
  tft.setTextFont(4);
  tft.drawString(value, x + 42, y + 28);
}

void drawWifiLine(int y) {
  tft.drawFastHLine(20, y - 12, 284, C_LINE);
  tft.setTextDatum(ML_DATUM);
  tft.setTextFont(2);
  if (wifiConnected()) {
    tft.setTextColor(C_GREEN, C_BG);
    tft.drawString("WiFi OK", 31, y);
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString(wifiIP(), 126, y);
  } else {
    tft.setTextColor(C_RED, C_BG);
    tft.drawString("WiFi OFF", 28, y);
  }
  tft.setTextDatum(TL_DATUM);
}

void drawNetworkStatus() {
  tft.setTextDatum(TR_DATUM);
  tft.setTextFont(1);

  if (wifiConnected()) {
    tft.setTextColor(C_GREEN, C_BG);
    tft.drawString("WiFi OK", 310, 8);
    tft.setTextColor(C_TEXT, C_BG);
    tft.drawString(wifiIP(), 310, 23);
  } else {
    tft.setTextColor(C_RED, C_BG);
    tft.drawString("WiFi OFF", 310, 15);
  }

  tft.setTextDatum(TL_DATUM);
}

void drawRemoteStatusLine() {
  tft.setTextDatum(MC_DATUM);
  tft.setTextFont(1);
  for (uint8_t i = 0; i < 4; i++) {
    int x = 208 + i * 22;
    uint16_t color = remoteStatus.valid ? (remoteStatus.rejillas[i] ? C_GREEN : C_RED) : C_MUTED;
    tft.fillCircle(x, 33, 5, color);
    tft.setTextColor(C_BG, color);
    tft.drawString(String(i + 1), x, 33);
  }
  tft.setTextDatum(TL_DATUM);
}

String outdoorTempText() {
  if (!weather.valid) return "--";
  return String(weather.outdoorTemp, 1);
}

const char* weatherLabel(int code) {
  if (code == 0) return "Sol";
  if (code == 1 || code == 2) return "Claro";
  if (code == 3) return "Nubes";
  if (code == 45 || code == 48) return "Niebla";
  if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return "Lluvia";
  if (code >= 71 && code <= 77) return "Nieve";
  if (code >= 95) return "Tormenta";
  return "Meteo";
}

void drawForecastLine(int y) {
  tft.setTextFont(1);
  tft.setTextDatum(ML_DATUM);

  tft.fillRoundRect(10, y - 8, 300, 18, 6, C_PANEL2);
  tft.drawRoundRect(10, y - 8, 300, 18, 6, C_LINE);

  if (!weather.valid) {
    tft.setTextColor(C_MUTED, C_PANEL2);
    tft.drawString("Meteo exterior pendiente", 18, y);
  } else {
    tft.setTextColor(C_YELLOW, C_PANEL2);
    tft.drawString(weatherLabel(weather.weatherCode), 18, y);

    tft.setTextColor(C_MUTED, C_PANEL2);
    tft.drawString("Min", 86, y);
    tft.drawString("Max", 146, y);
    tft.drawString("Lluvia", 208, y);

    tft.setTextColor(C_TEXT, C_PANEL2);
    tft.drawString(String(weather.tempMinToday, 0) + "C", 112, y);
    tft.drawString(String(weather.tempMaxToday, 0) + "C", 174, y);
    tft.drawString(String(weather.precipProb, 0) + "%", 258, y);
  }
  tft.setTextDatum(TL_DATUM);
}

void drawMessageOverlay() {
  if (!showMessage) return;
  tft.fillRoundRect(20, 92, 280, 48, 10, C_PANEL2);
  tft.drawRoundRect(20, 92, 280, 48, 10, C_YELLOW);
  tft.setTextColor(C_TEXT, C_PANEL2);
  tft.setTextDatum(MC_DATUM);
  tft.setTextFont(2);
  tft.drawString(tempMessage, 160, 116);
  tft.setTextDatum(TL_DATUM);
}

void handleMessageTimeout() {
  if (!showMessage) return;
  if (millis() - messageStart > messageDuration) {
    showMessage = false;
    forceRedraw = true;
    if (messageBacklightWake) {
      messageBacklightWake = false;
      lastUserActivity = millis();
    }
    return;
  }
}

/* ===================== UI SCREENS ===================== */
void drawOffScreen() {
  drawBackground();
  drawHeader("SISTEMA OFF", false);
  drawNetworkStatus();
  drawRemoteStatusLine();

  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_TEXT, C_BG);
  tft.setTextFont(7);
  tft.drawString(String(state.currentTemp, 1), 160, 86);

  tft.setTextFont(4);
  tft.setTextColor(C_TEXT, C_BG);
  tft.drawString("o", 238, 56); // pseudo grado
  tft.drawFastHLine(124, 123, 72, C_RED);

  tft.setTextFont(2);
  tft.setTextColor(C_TEXT, C_BG);
  tft.drawString("HUM " + String(state.currentHum, 0) + "%", 86, 148);
  tft.drawString("EXT " + outdoorTempText() + "C", 226, 148);

  drawForecastLine(168);
  drawButton(btnPowerOff);

  drawMessageOverlay();
  tft.setTextDatum(TL_DATUM);
}

void drawOnScreen() {
  drawBackground();
  drawHeader("SISTEMA ON", true);
  drawNetworkStatus();
  drawRemoteStatusLine();

  drawCard(10, 40, 145, 58,
           "TEMPERATURA",
           String(state.currentTemp, 1),
           C_BLUE,
           ICON_TEMP);

  drawCard(165, 40, 145, 58,
           "HUMEDAD",
           String(state.currentHum, 0) + "%",
           C_CYAN,
           ICON_HUM);

  drawCard(10, 100, 145, 58,
           "TEMP MIN",
           String(state.minTemp, 1),
           C_YELLOW,
           ICON_TEMP);

  drawCard(165, 100, 145, 58,
           "EXTERIOR",
           outdoorTempText(),
           C_PURPLE,
           ICON_TEMP);

  drawForecastLine(172);

  drawButton(btnPowerOn);
  drawButton(btnTempDn);
  drawButton(btnTempUp);
  drawTimerButton();

  drawMessageOverlay();
}

void rememberDisplaySnapshot() {
  lastPowerOn = state.powerOn;
  lastTemp = state.currentTemp;
  lastHum = state.currentHum;
  lastMinTemp = state.minTemp;
  lastTimer = timerRemainingMinutes();
  lastWifi = wifiConnected();
  lastWeatherValid = weather.valid;
  lastOutdoorTemp = weather.outdoorTemp;
  lastWeatherMin = weather.tempMinToday;
  lastWeatherMax = weather.tempMaxToday;
  lastPrecipProb = weather.precipProb;
  lastRemoteValid = remoteStatus.valid;
  lastRemoteAire = remoteStatus.aireEncendido;
  for (uint8_t i = 0; i < 4; i++) lastRejillas[i] = remoteStatus.rejillas[i];
}

void showActionMessage(const char* text, bool onScreen) {
  showMessage = true;
  tempMessage = text;
  messageStart = millis();
  messageDuration = 2500UL;
  wakeBacklightForMessage();
  forceRedraw = true;

  if (onScreen) drawOnScreen(); else drawOffScreen();
  rememberDisplaySnapshot();
  forceRedraw = false;
}

/* ===================== DISPLAY ===================== */
void updateDisplay() {
  if (millis() - lastDisplay < DISPLAY_INTERVAL) return;
  lastDisplay = millis();

  uint16_t timerNow = timerRemainingMinutes();
  bool wifiNow = wifiConnected();

  bool changed = forceRedraw ||
    lastPowerOn != state.powerOn ||
    abs(lastTemp - state.currentTemp) >= 0.1 ||
    abs(lastHum - state.currentHum) >= 1 ||
    abs(lastMinTemp - state.minTemp) >= 0.1 ||
    lastTimer != timerNow ||
    lastWifi != wifiNow ||
    lastWeatherValid != weather.valid ||
    abs(lastOutdoorTemp - weather.outdoorTemp) >= 0.1 ||
    abs(lastWeatherMin - weather.tempMinToday) >= 1 ||
    abs(lastWeatherMax - weather.tempMaxToday) >= 1 ||
    abs(lastPrecipProb - weather.precipProb) >= 1 ||
    lastRemoteValid != remoteStatus.valid ||
    lastRemoteAire != remoteStatus.aireEncendido ||
    lastRejillas[0] != remoteStatus.rejillas[0] ||
    lastRejillas[1] != remoteStatus.rejillas[1] ||
    lastRejillas[2] != remoteStatus.rejillas[2] ||
    lastRejillas[3] != remoteStatus.rejillas[3];

  if (!changed) return;

  if (state.powerOn) drawOnScreen(); else drawOffScreen();

  rememberDisplaySnapshot();
  forceRedraw = false;
}

/* ===================== BOOT ===================== */
void drawBootScreen() {
  drawBackground();
  tft.setTextColor(C_TEXT, C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.setTextFont(4);
  tft.drawString("ESP32 TEMP CTRL", 160, 90);
  tft.setTextFont(2);
  tft.setTextColor(C_MUTED, C_BG);
  tft.drawString("Iniciando...", 160, 130);
  tft.setTextDatum(TL_DATUM);
}

/* ===================== SETUP ===================== */
void setup() {
  Serial.begin(115200);

  tft.init();
  setupBacklight();
  tft.setRotation(1);
  tft.invertDisplay(true);   // si los colores salen invertidos, cambia a false
  drawBootScreen();

  touchSPI.begin(TOUCH_SCLK, TOUCH_MISO, TOUCH_MOSI, TOUCH_CS);
  touch.begin(touchSPI);
  touch.setRotation(1);

  dht.begin();

  state = { false, 0, 0, 18.0f, 0, 0 };
  weather = { false, 0, 0, 0, 0, 0, 0 };
  remoteStatus = { false, false, { false, false, false, false }, 0 };

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 8000) delay(250);

  setupApi();
  forceRedraw = true;
}

/* ===================== LOOP ===================== */
void loop() {
  server.handleClient();
  handleTouch();
  readSensor();
  readControlStatus();
  readWeather();
  handleTemperatureLogic();
  handleTimerLogic();
  handleMessageTimeout();
  updateDisplay();
  handleBacklightTimeout();
}
