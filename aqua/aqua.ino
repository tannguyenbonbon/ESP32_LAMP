#define BLYNK_TEMPLATE_ID ""
#define BLYNK_TEMPLATE_NAME ""
#define BLYNK_AUTH_TOKEN ""

#include <WiFi.h>
#include <BlynkSimpleEsp32.h>

#include <OneWire.h>
#include <DallasTemperature.h>

#include <Adafruit_Sensor.h>
#include <DHT.h>
#include <DHT_U.h>

#include <time.h>


#define RELAY_PIN       13
#define BUTTON_PIN      15

#define DEBOUNCE_MS     30        // thời gian chống dội
#define LONG_PRESS_MS   1000      // ngưỡng nhấn dài (1s)

#define DHTPIN          4
#define DHTTYPE         DHT11     // DHT 11

DHT_Unified dht(DHTPIN, DHTTYPE);
sensor_t sensor;
uint32_t delayMS;

BlynkTimer blynk_timer; 

void myTimer() 
{
  sensors_event_t tempEvent, humEvent;

  dht.temperature().getEvent(&tempEvent);
  dht.humidity().getEvent(&humEvent);

  float t = NAN, h = NAN;

  if (isnan(tempEvent.temperature)) {
    // Serial.println(F("Error reading temperature!"));
  } else {
    t = tempEvent.temperature;
    // Serial.print(F("Temperature: "));
    // Serial.print(t);
    // Serial.println(F("°C"));
  }

  if (isnan(humEvent.relative_humidity)) {
    // Serial.println(F("Error reading humidity!"));
  } else {
    h = humEvent.relative_humidity;
    // Serial.print(F("Humidity: "));
    // Serial.print(h);
    // Serial.println(F("%"));
  }

  // Gửi lên Blynk (chỉ gửi khi có số hợp lệ)
  if (!isnan(t)) Blynk.virtualWrite(V1, t);
  if (!isnan(h)) Blynk.virtualWrite(V2, h);
}

// VN UTC+7, không DST
const long GMT_OFFSET_SEC = 7 * 3600;
const int  DST_OFFSET_SEC = 0;
const char* NTP_SERVER = "pool.ntp.org";

struct tm t;

bool syncTimeNTP(uint32_t timeout_ms = 15000) {
  configTime(GMT_OFFSET_SEC, DST_OFFSET_SEC, NTP_SERVER);
  struct tm tmNow;
  uint32_t t0 = millis();
  while (millis() - t0 < timeout_ms) {
    if (getLocalTime(&tmNow)) return true;
    delay(200);
  }
  return false;
}

void lampSchedulerSimple() {
  static bool lampOn = false;
  static unsigned long lastCheck = 0;

  if (millis() - lastCheck < 3000) return; // kiểm tra mỗi ~3s
  lastCheck = millis();

  struct tm now;
  if (!getLocalTime(&now)) return; // chưa có thời gian thì bỏ qua vòng này

  int hour = now.tm_hour; // giờ địa phương [0..23]
  bool shouldOn = (hour >= 18 && hour < 24);

  if (shouldOn != lampOn) {
    lampOn = shouldOn;
    control_relay(lampOn ? HIGH : LOW);
    // digitalWrite(LAMP_PIN, lampOn ? HIGH : LOW);
    // Serial.printf("Đèn %s lúc %02d:%02d:%02d\n",
    //               lampOn ? "BẬT" : "TẮT", now.tm_hour, now.tm_min, now.tm_sec);
  }
}

struct WifiCredential 
{
  const char* ssid;
  const char* pass;
};

WifiCredential creds[] = {
  {"71DB",   "25252525"},
  {"CENTRAL SPACE 69L1B", "central69"},
  {"iP11Pro", "123456677"}
};

const size_t NUM_CREDS = sizeof(creds) / sizeof(creds[0]);

// Tham số cấu hình
const uint32_t CONNECT_TIMEOUT_MS = 10000; // thời gian chờ cho mỗi SSID
const uint32_t RETRY_INTERVAL_MS  = 5000;  // khoảng thời gian đợi trước khi thử lại vòng mới

uint8_t wifi_reconnect_cnt = 0;
uint8_t blynk_reconnect_cnt = 0;

bool tryConnectIdx(size_t idx, uint32_t timeout_ms) {
  Serial.printf("Trying SSID[%u]: %s\n", (unsigned)idx, creds[idx].ssid);

  WiFi.disconnect(true);
  delay(50);
  WiFi.begin(creds[idx].ssid, creds[idx].pass);

  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeout_ms) {
    delay(200);
    Serial.print('.');
  }
  Serial.printf("\n");

  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("Connected to %s | IP: %s\n",
                  WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }
  Serial.printf("Failed: %s\n", creds[idx].ssid);
  return false;
}

void connectInOrder() {
  for (size_t i = 0; i < NUM_CREDS; ++i) {
    if (tryConnectIdx(i, CONNECT_TIMEOUT_MS)) 
    {
      wifi_reconnect_cnt = 0;
      return; // thành công -> dừng
    }
  }
  Serial.println("All networks failed in this round.");
}
// #define OFFICE
// #ifdef  OFFICE
//   const char* WIFI_SSID = "CENTRAL SPACE 69L1B";
//   const char* WIFI_PASS = "central69";
// #else
//   const char* WIFI_SSID = "71DB";
//   const char* WIFI_PASS = "25252525";
// #endif

// ===== LED =====
#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

// ===== Task handles =====
TaskHandle_t hTaskBlynkCore0    = NULL;
TaskHandle_t hTaskLedCore0      = NULL;
TaskHandle_t hTaskDS18B20Core1  = NULL;
TaskHandle_t hBtnTaskCore1      = NULL;

// ===== LED CONTROL =====
const uint32_t LED_PERIOD_MS = 500;

// ===== DS18B20 =====
#define ONEWIRE_PIN     4       // DQ
#define CYCLE_DELAY     10000   //10s

OneWire oneWire(ONEWIRE_PIN);
DallasTemperature sensors(&oneWire);

inline void ledWriteRaw(bool on) {
  digitalWrite(LED_BUILTIN, on ? HIGH : LOW);
}
inline void ledOff() {
  ledWriteRaw(false);
}
inline void ledOn() {
  ledWriteRaw(true);
}

void TaskBlynkCore0(void* pv) 
{
  Serial.printf("[Core %d] TaskBlynkCore0 start\n", xPortGetCoreID());

  WiFi.mode(WIFI_STA);
  connectInOrder();
  // WiFi.begin(WIFI_SSID, WIFI_PASS);
  // Serial.printf("Connecting to WiFi: %s\n", WIFI_SSID);

  while (WiFi.status() != WL_CONNECTED)
  {
    static uint16_t count = 0;
    count += 1;
    if(count >= 600)
    {
      ESP.restart();
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }

  syncTimeNTP();

  xTaskCreatePinnedToCore(TaskLedCore0, "TaskLedCore0", 2048, NULL, 2, &hTaskLedCore0, 0);

  // Serial.printf("\nWiFi Connected. IP Address: %s\n", WiFi.localIP().toString().c_str());

  Blynk.config(BLYNK_AUTH_TOKEN);

  blynk_timer.setInterval(60000L, myTimer); 

  delay(500);

  // If use your server: 
  //Blynk.config(BLYNK_AUTH_TOKEN, "blynk.cloud", 443);

  uint32_t lastAttempt = 0;

  while (1) 
  {
    Blynk.run();

    blynk_timer.run();

    uint32_t now = millis();

    if (WiFi.status() != WL_CONNECTED) 
    {
      if (millis() - lastAttempt >= RETRY_INTERVAL_MS) 
      {
        wifi_reconnect_cnt++;
        if(wifi_reconnect_cnt > 10)
        {
          ESP.restart();
        }
        lastAttempt = millis();
        connectInOrder();
      }
    } 
    else
    {
      if (!Blynk.connected() && (now - lastAttempt >= 5000)) 
      {
        blynk_reconnect_cnt++;
        if(blynk_reconnect_cnt > 10)
        {
          ESP.restart();
        }
        Serial.printf("Blynk reconnect...\n");
        Blynk.connect(2000);
        lastAttempt = now;
      }
      else
      {
        blynk_reconnect_cnt = 0;
      }
      vTaskDelay(pdMS_TO_TICKS(500));  
    }
    if (!getLocalTime(&t)) syncTimeNTP(5000);
  }
}

void TaskLedCore0(void* pv) {
  Serial.printf("[Core %d] TaskLedCore0 start\n", xPortGetCoreID());

  pinMode(LED_BUILTIN, OUTPUT);
  ledOff();

  bool state = false;
  uint32_t lastToggle = millis();

  static uint32_t lastAttempt = 0;

  while (1) {

    if (Blynk.connected()) 
    {
      if (millis() - lastToggle >= LED_PERIOD_MS) 
      {
        state = !state;
        ledWriteRaw(state);
        lastToggle = millis();
      }
      vTaskDelay(pdMS_TO_TICKS(5));
    }
    else 
    {
      if (state) 
      {
        state = false;
        ledOff();
      }
      vTaskDelay(pdMS_TO_TICKS(500));
    }
  }
}

#ifdef DS18B20
void TaskDS18B20Core1(void*)
{
  Serial.printf("[Core %d] TaskDS18B20Core1 start\n", xPortGetCoreID());

  sensors.setWaitForConversion(false);
  sensors.setResolution(12);

  const uint32_t SAMPLE_PERIOD_MS = 10000;  // READ EVERY 10s
  bool converting = false;

  for (;;) 
  {
    if (!converting) 
    {
      sensors.requestTemperatures();
      converting = true;
    }

    if (converting && sensors.isConversionComplete()) 
    {
      float tC = sensors.getTempCByIndex(0);
      if (tC == DEVICE_DISCONNECTED_C || tC < -55 || tC > 125) {
        Serial.printf("DS18B20 error/disconnected\n");
      } else {
        Serial.printf("Temp: %.2f °C\n", tC);
        // (tuỳ chọn) gửi Blynk: Blynk.virtualWrite(V10, tC);
      }
      converting = false;
    }

    vTaskDelay(pdMS_TO_TICKS(CYCLE_DELAY));  // yield CPU, tránh WDT
  }
}
#endif

typedef enum
{
  SHORT_PRESS,
  LONG_PRESS
}btn_press_t;

static void ButtonTaskCore1(void* pv) 
{
  pinMode(BUTTON_PIN, INPUT);      // kéo lên trong, nhấn -> LOW

  bool stableState   = digitalRead(BUTTON_PIN); // trạng thái đã ổn định
  bool lastRead      = stableState;          // lần đọc gần nhất
  unsigned long tEdge = millis();            // thời điểm vừa đổi mức (nghi ngờ dội)
  unsigned long tPressStart = 0;

  bool status = 0;

  for (;;) 
  {
    bool reading = digitalRead(BUTTON_PIN);

    if (reading != lastRead) {
      lastRead = reading;
      tEdge = millis();
    }

    if ((millis() - tEdge) >= DEBOUNCE_MS && reading != stableState) 
    {
      stableState = reading;

      if (stableState == HIGH) 
      {
        // nhấn
        tPressStart = millis();
        // Serial.printf("[BTN] PRESSED\n");
      } 
      else 
      {
        // nhả
        unsigned long dur = millis() - tPressStart;
        uint8_t press_type = dur >= LONG_PRESS_MS ? LONG_PRESS : SHORT_PRESS;
        Serial.printf("BUTTON RELEASED  dur=%lums  %s\n",
                      dur, (dur >= LONG_PRESS_MS) ? "LONG PRESS" : "SHORT PRESS");
        status = !status;

        if(press_type == LONG_PRESS)
        {
          // Serial.printf("LONG PRESS ACTION\n");
        }
        else if(press_type == SHORT_PRESS)
        {
          control_relay(status);
          // Serial.printf("SHORT PRESS ACTION\n");
        }
        else
        {
          Serial.printf("Invalid Press Type!\n");
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.print("\n\n");

  pinMode(RELAY_PIN, OUTPUT);

  dht.begin();

  // ======================================== CORE 0 ========================================

  // Create Blynk Server Task on Core 0
  xTaskCreatePinnedToCore(TaskBlynkCore0, "TaskBlynkCore0", 8192, NULL, 3, &hTaskBlynkCore0, 0);

  // ======================================== CORE 1 ========================================

  xTaskCreatePinnedToCore(ButtonTaskCore1, "ButtonTaskCore1", 2048, NULL, 1, &hBtnTaskCore1, 1);

  // sensors.begin();
  // delay(1000);

  // // // Create read DS18B20 on Core 1
  // xTaskCreatePinnedToCore(TaskDS18B20Core1, "TaskDS18B20Core1", 4096, NULL, 2, &hTaskDS18B20Core1, 1);
}

void loop() 
{
  lampSchedulerSimple();

  vTaskDelay(pdMS_TO_TICKS(1000));
}

//=========================================================================
static bool relay_st = 0;
static void control_relay(uint8_t status)
{
  // Serial.printf("Control Relay: %d\n", status);
  if(status == 1)
  {
    relay_st = 1;
    digitalWrite(RELAY_PIN, HIGH);
  }
  else
  {
    relay_st = 0;
    digitalWrite(RELAY_PIN, LOW);
  }
}

//========================================================================

BLYNK_WRITE(InternalPinDBG) {
  if (String(param.asStr()) == "reboot") {
    ESP.restart();
  }
}

BLYNK_WRITE(V0) 
{
  int pinValue = param.asInt();
  control_relay(pinValue);
  // Serial.printf("V0 Value: %d\n", pinValue);
}