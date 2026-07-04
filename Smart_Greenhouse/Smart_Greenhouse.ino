/*
 * ВКР №1: Система "Умная теплица" с веб-интерфейсом
 * Платформа: ESP32 ("Йотик 32В")
 *
 * Функции:
 *   - измерение температуры и влажности воздуха (DHT22)
 *   - измерение освещённости (BH1750, I2C)
 *   - автоматическое управление вентилятором и досветкой по уставкам с гистерезисом
 *   - веб-интерфейс (HTTP + WebSocket) для мониторинга и ручного управления
 *   - сохранение уставок в энергонезависимой памяти (Preferences)
 *
 * Библиотеки: DHT sensor library, BH1750, WebSockets (Markus Sattler), ArduinoJson
 */

#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <Wire.h>
#include <BH1750.h>
#include <DHT.h>
#include <Preferences.h>
#include <ArduinoJson.h>

// ----------------- Настройки сети -----------------
const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";

// ----------------- Пины -----------------
#define PIN_DHT       4
#define DHT_TYPE      DHT22
#define PIN_RELAY_FAN 26   // реле вентилятора
#define PIN_RELAY_LED 27   // реле досветки (фитолента)

// Реле обычно с активным НИЗКИМ уровнем
#define RELAY_ON   LOW
#define RELAY_OFF  HIGH

// ----------------- Объекты -----------------
DHT dht(PIN_DHT, DHT_TYPE);
BH1750 lightMeter;
WebServer server(80);
WebSocketsServer webSocket(81);
Preferences prefs;

// ----------------- Уставки (загружаются из памяти) -----------------
struct Settings {
  float tempHigh = 28.0;   // включить вентилятор выше этой температуры
  float tempLow  = 25.0;   // выключить вентилятор ниже этой температуры
  float humHigh  = 80.0;   // включить вентилятор выше этой влажности
  float humLow   = 65.0;   // выключить вентилятор ниже этой влажности
  float luxLow   = 1500.0; // включить досветку ниже этой освещённости
  bool  autoMode = true;   // авто/ручной режим
} cfg;

// ----------------- Текущее состояние -----------------
float gTemp = NAN, gHum = NAN, gLux = NAN;
bool  fanState = false;
bool  ledState = false;
unsigned long lastSensorRead = 0;
const unsigned long SENSOR_PERIOD = 2000; // мс

// ----------------- Веб-страница (хранится во flash) -----------------
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html lang="ru"><head><meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Умная теплица</title>
<style>
 body{font-family:Arial,sans-serif;background:#10331f;color:#eef;margin:0;padding:16px}
 h1{font-size:20px;text-align:center}
 .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:12px;margin:16px 0}
 .card{background:#1d5235;border-radius:12px;padding:16px;text-align:center}
 .val{font-size:28px;font-weight:bold}
 .unit{font-size:14px;opacity:.8}
 .ctrl{background:#1d5235;border-radius:12px;padding:16px;margin:8px 0}
 button{background:#3fae6a;border:none;color:#fff;padding:10px 16px;border-radius:8px;font-size:15px;cursor:pointer;margin:4px}
 button.off{background:#888}
 label{display:inline-block;width:170px}
 input{width:70px;padding:4px;border-radius:6px;border:none}
 .row{margin:6px 0}
</style></head><body>
<h1>🌱 Умная теплица — мониторинг и управление</h1>
<div class="grid">
 <div class="card"><div class="unit">Температура</div><div class="val"><span id="t">--</span>°C</div></div>
 <div class="card"><div class="unit">Влажность</div><div class="val"><span id="h">--</span>%</div></div>
 <div class="card"><div class="unit">Освещённость</div><div class="val"><span id="l">--</span><span class="unit"> лк</span></div></div>
</div>
<div class="ctrl">
 <b>Режим:</b> <button id="mode" onclick="send({cmd:'mode'})">--</button>
</div>
<div class="ctrl">
 <b>Вентилятор:</b> <span id="fan">--</span>
 <button onclick="send({cmd:'fan',v:1})">Вкл</button>
 <button class="off" onclick="send({cmd:'fan',v:0})">Выкл</button>
</div>
<div class="ctrl">
 <b>Досветка:</b> <span id="led">--</span>
 <button onclick="send({cmd:'led',v:1})">Вкл</button>
 <button class="off" onclick="send({cmd:'led',v:0})">Выкл</button>
</div>
<div class="ctrl">
 <b>Уставки</b>
 <div class="row"><label>Темп. вкл/выкл, °C</label><input id="tH"><input id="tL"></div>
 <div class="row"><label>Влажн. вкл/выкл, %</label><input id="hH"><input id="hL"></div>
 <div class="row"><label>Освещ. порог, лк</label><input id="lL"></div>
 <button onclick="saveCfg()">Сохранить</button>
</div>
<script>
 let ws=new WebSocket('ws://'+location.hostname+':81/');
 ws.onmessage=e=>{let d=JSON.parse(e.data);
  t.textContent=d.t.toFixed(1);h.textContent=d.h.toFixed(1);l.textContent=Math.round(d.l);
  fan.textContent=d.fan?'ВКЛ':'выкл';led.textContent=d.led?'ВКЛ':'выкл';
  mode.textContent=d.auto?'АВТО':'РУЧНОЙ';mode.className=d.auto?'':'off';
  if(document.activeElement.tagName!='INPUT'){
   tH.value=d.tH;tL.value=d.tL;hH.value=d.hH;hL.value=d.hL;lL.value=d.lL;}
 };
 function send(o){ws.send(JSON.stringify(o));}
 function saveCfg(){send({cmd:'cfg',tH:+tH.value,tL:+tL.value,hH:+hH.value,hL:+hL.value,lL:+lL.value});}
</script></body></html>
)rawliteral";

// ----------------- Прототипы -----------------
void loadSettings();
void saveSettings();
void readSensors();
void applyControl();
void broadcastState();
void onWsEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t len);

void setup() {
  Serial.begin(115200);
  pinMode(PIN_RELAY_FAN, OUTPUT);
  pinMode(PIN_RELAY_LED, OUTPUT);
  digitalWrite(PIN_RELAY_FAN, RELAY_OFF);
  digitalWrite(PIN_RELAY_LED, RELAY_OFF);

  dht.begin();
  Wire.begin();
  if (!lightMeter.begin()) Serial.println("BH1750 не найден!");

  loadSettings();

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Подключение к Wi-Fi");
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
    delay(400); Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("\nIP-адрес: "); Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nНе удалось подключиться, запуск точки доступа...");
    WiFi.softAP("SmartGreenhouse", "12345678");
    Serial.print("AP IP: "); Serial.println(WiFi.softAPIP());
  }

  server.on("/", []() { server.send_P(200, "text/html", INDEX_HTML); });
  server.begin();
  webSocket.begin();
  webSocket.onEvent(onWsEvent);
}

void loop() {
  server.handleClient();
  webSocket.loop();

  if (millis() - lastSensorRead >= SENSOR_PERIOD) {
    lastSensorRead = millis();
    readSensors();
    applyControl();
    broadcastState();
  }
}

void readSensors() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t)) gTemp = t;
  if (!isnan(h)) gHum = h;
  float lux = lightMeter.readLightLevel();
  if (lux >= 0) gLux = lux;
}

// Автоматическое управление с гистерезисом
void applyControl() {
  if (!cfg.autoMode) return;

  // Вентилятор: включаем по температуре ИЛИ влажности, выключаем когда оба ниже нижней границы
  if (!fanState) {
    if (gTemp > cfg.tempHigh || gHum > cfg.humHigh) fanState = true;
  } else {
    if (gTemp < cfg.tempLow && gHum < cfg.humLow) fanState = false;
  }

  // Досветка: включаем при недостатке света
  ledState = (gLux < cfg.luxLow);

  digitalWrite(PIN_RELAY_FAN, fanState ? RELAY_ON : RELAY_OFF);
  digitalWrite(PIN_RELAY_LED, ledState ? RELAY_ON : RELAY_OFF);
}

void broadcastState() {
  StaticJsonDocument<256> doc;
  doc["t"] = isnan(gTemp) ? 0 : gTemp;
  doc["h"] = isnan(gHum) ? 0 : gHum;
  doc["l"] = isnan(gLux) ? 0 : gLux;
  doc["fan"] = fanState;
  doc["led"] = ledState;
  doc["auto"] = cfg.autoMode;
  doc["tH"] = cfg.tempHigh; doc["tL"] = cfg.tempLow;
  doc["hH"] = cfg.humHigh;  doc["hL"] = cfg.humLow;
  doc["lL"] = cfg.luxLow;
  char buf[256];
  size_t n = serializeJson(doc, buf);
  webSocket.broadcastTXT(buf, n);
}

void onWsEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t len) {
  if (type != WStype_TEXT) return;
  StaticJsonDocument<256> doc;
  if (deserializeJson(doc, payload, len)) return;
  String cmd = doc["cmd"] | "";

  if (cmd == "mode") {
    cfg.autoMode = !cfg.autoMode;
    saveSettings();
  } else if (cmd == "fan") {
    cfg.autoMode = false;            // ручное управление отключает авто
    fanState = doc["v"];
    digitalWrite(PIN_RELAY_FAN, fanState ? RELAY_ON : RELAY_OFF);
  } else if (cmd == "led") {
    cfg.autoMode = false;
    ledState = doc["v"];
    digitalWrite(PIN_RELAY_LED, ledState ? RELAY_ON : RELAY_OFF);
  } else if (cmd == "cfg") {
    cfg.tempHigh = doc["tH"]; cfg.tempLow = doc["tL"];
    cfg.humHigh  = doc["hH"]; cfg.humLow  = doc["hL"];
    cfg.luxLow   = doc["lL"];
    saveSettings();
  }
  broadcastState();
}

void loadSettings() {
  prefs.begin("greenhouse", true);
  cfg.tempHigh = prefs.getFloat("tH", cfg.tempHigh);
  cfg.tempLow  = prefs.getFloat("tL", cfg.tempLow);
  cfg.humHigh  = prefs.getFloat("hH", cfg.humHigh);
  cfg.humLow   = prefs.getFloat("hL", cfg.humLow);
  cfg.luxLow   = prefs.getFloat("lL", cfg.luxLow);
  cfg.autoMode = prefs.getBool("auto", cfg.autoMode);
  prefs.end();
}

void saveSettings() {
  prefs.begin("greenhouse", false);
  prefs.putFloat("tH", cfg.tempHigh);
  prefs.putFloat("tL", cfg.tempLow);
  prefs.putFloat("hH", cfg.humHigh);
  prefs.putFloat("hL", cfg.humLow);
  prefs.putFloat("lL", cfg.luxLow);
  prefs.putBool("auto", cfg.autoMode);
  prefs.end();
}
