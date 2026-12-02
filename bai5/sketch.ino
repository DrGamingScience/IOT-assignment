#include <ArduinoJson.h>
#include <DHTesp.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <ctype.h>
#include <time.h>

constexpr int DHT_PIN = 15;
constexpr int PIR_PIN = 12;
constexpr int LED_PIN = 32;
constexpr uint32_t PERIOD_MS = 20000;
constexpr uint32_t MIN_POST_GAP_MS = 15000;
constexpr uint32_t DHT_RETRY_MS = 2000;
constexpr uint32_t WIFI_RETRY_MS = 5000;
constexpr uint16_t HTTP_TIMEOUT_MS = 5000;
constexpr time_t MIN_VALID_TIME = 1704067200;  // 2024-01-01 UTC
constexpr size_t WRITE_KEY_LENGTH = 16;
constexpr char THINGSPEAK_URL[] = "https://api.thingspeak.com/update.json";

// DigiCert Global Root G2, used to verify the ThingSpeak server certificate.
constexpr char THINGSPEAK_ROOT_CA[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDjjCCAnagAwIBAgIQAzrx5qcRqaC7KGSxHQn65TANBgkqhkiG9w0BAQsFADBh
MQswCQYDVQQGEwJVUzEVMBMGA1UEChMMRGlnaUNlcnQgSW5jMRkwFwYDVQQLExB3
d3cuZGlnaWNlcnQuY29tMSAwHgYDVQQDExdEaWdpQ2VydCBHbG9iYWwgUm9vdCBH
MjAeFw0xMzA4MDExMjAwMDBaFw0zODAxMTUxMjAwMDBaMGExCzAJBgNVBAYTAlVT
MRUwEwYDVQQKEwxEaWdpQ2VydCBJbmMxGTAXBgNVBAsTEHd3dy5kaWdpY2VydC5j
b20xIDAeBgNVBAMTF0RpZ2lDZXJ0IEdsb2JhbCBSb290IEcyMIIBIjANBgkqhkiG
9w0BAQEFAAOCAQ8AMIIBCgKCAQEAuzfNNNx7a8myaJCtSnX/RrohCgiN9RlUyfuI
2/Ou8jqJkTx65qsGGmvPrC3oXgkkRLpimn7Wo6h+4FR1IAWsULecYxpsMNzaHxmx
1x7e/dfgy5SDN67sH0NO3Xss0r0upS/kqbitOtSZpLYl6ZtrAGCSYP9PIUkY92eQ
q2EGnI/yuum06ZIya7XzV+hdG82MHauVBJVJ8zUtluNJbd134/tJS7SsVQepj5Wz
tCO7TG1F8PapspUwtP1MVYwnSlcUfIKdzXOS0xZKBgyMUNGPHgm+F6HmIcr9g+UQ
vIOlCsRnKPZzFBQ9RnbDhxSJITRNrw9FDKZJobq7nMWxM4MphQIDAQABo0IwQDAP
BgNVHRMBAf8EBTADAQH/MA4GA1UdDwEB/wQEAwIBhjAdBgNVHQ4EFgQUTiJUIBiV
5uNu5g/6+rkS7QYXjzkwDQYJKoZIhvcNAQELBQADggEBAGBnKJRvDkhj6zHd6mcY
1Yl9PMWLSn/pvtsrF9+wX3N3KjITOYFnQoQj8kVnNeyIv/iPsGEMNKSuIEyExtv4
NeF22d+mQrvHRAiGfzZ0JFrabA0UWTW98kndth/Jsw1HKj2ZL7tcu7XUIOGZX1NG
Fdtom/DzMNU+MeKNhJ7jitralj41E6Vf8PlwUHBHQRFXGU7Aj64GxJUTFy8bJZ91
8rGOmaFvE7FBcf6IKshPECBV1/MUReXgRPTqh5Uykw7+U0b6LJ3/iyK5S9kJRaTe
pLiaWN0bfVKfjllDiIGknibVb63dDcY3fe0Dkhvld1927jyNxF1WW6LZZm6zNTfl
MrY=
-----END CERTIFICATE-----
)PEM";

struct Reading {
  float temperature;
  float humidity;
  int motion;
  bool fromEvent;
  char writeKey[WRITE_KEY_LENGTH + 1];
};

struct PostResult {
  bool attempted;
  bool fromEvent;
  uint32_t startedAt;
  uint32_t finishedAt;
};

void logResponse(const Reading &reading, int code, String response);
void sendThingSpeak(const Reading &reading);

DHTesp dht;
QueueHandle_t readings;
QueueHandle_t results;
bool workerReady = false;
bool postInProgress = false;
bool hasPosted = false;
bool motionPending = false;
bool previousMotion = false;
bool waitForDht = false;
bool clockNoticeShown = false;
uint32_t lastPostStarted = 0;
uint32_t lastPostFinished = 0;
uint32_t lastDhtFailure = 0;
uint32_t lastWifiAttempt = 0;
uint32_t scheduleStarted = 0;
char writeKey[WRITE_KEY_LENGTH + 1] = {};

void readWriteKey() {
  static char input[WRITE_KEY_LENGTH + 1];
  static size_t length = 0;
  static bool invalid = false;
  while (Serial.available() > 0) {
    const int ch = Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (!invalid && length == WRITE_KEY_LENGTH) {
        memcpy(writeKey, input, sizeof(writeKey));
        Serial.println("[CONFIG] Write API key received.");
      } else if (invalid || length > 0) {
        Serial.println("[CONFIG] Enter the 16-character ThingSpeak Write API key.");
      }
      memset(input, 0, sizeof(input));
      length = 0;
      invalid = false;
    } else if (length < WRITE_KEY_LENGTH && isalnum(ch)) {
      input[length++] = static_cast<char>(ch);
    } else {
      invalid = true;
    }
  }
}

void logResponse(const Reading &reading, int code, String response) {
  response.trim();
  Serial.printf("POST [%s] {\"field1\":%.1f,\"field2\":%.1f,\"field3\":%d} -> %d ",
                reading.fromEvent ? "PIR" : "periodic", reading.temperature,
                reading.humidity, reading.motion, code);
  if (code < 0) {
    Serial.printf("[TRANSPORT] %s\n", HTTPClient::errorToString(code).c_str());
  } else if (code >= 400 && code < 500) {
    Serial.println("[CLIENT] Check the Write API key and request.");
  } else if (code == 200 && response == "0") {
    Serial.println("[REJECTED] Body is 0. Check the channel update interval.");
  } else if (code != 200) {
    Serial.println("[HTTP] Unexpected status.");
  } else {
    JsonDocument reply;
    const auto error = deserializeJson(reply, response);
    const int entryId = reply["entry_id"] | 0;
    const int channelId = reply["channel_id"] | 0;
    if (error || entryId <= 0 || channelId <= 0) {
      Serial.println("[RESPONSE] Missing valid channel_id or entry_id.");
    } else {
      Serial.printf("{\"channel_id\":%d,\"entry_id\":%d}\n", channelId, entryId);
    }
  }
}

void sendThingSpeak(const Reading &reading) {
  JsonDocument payload;
  payload["api_key"] = reading.writeKey;
  payload["field1"] = reading.temperature;
  payload["field2"] = reading.humidity;
  payload["field3"] = reading.motion;
  String body;
  serializeJson(payload, body);

  WiFiClientSecure client;
  client.setCACert(THINGSPEAK_ROOT_CA);
  client.setHandshakeTimeout(5);
  HTTPClient http;
  http.setConnectTimeout(HTTP_TIMEOUT_MS);
  http.setTimeout(HTTP_TIMEOUT_MS);
  int code = HTTPC_ERROR_CONNECTION_REFUSED;
  String response;
  if (http.begin(client, THINGSPEAK_URL)) {
    http.addHeader("Content-Type", "application/json");
    code = http.POST(body);
    if (code == 200) {
      response = http.getString();
    }
  }
  http.end();
  logResponse(reading, code, response);
}

void postWorker(void *) {
  Reading reading;
  for (;;) {
    if (xQueueReceive(readings, &reading, portMAX_DELAY) != pdTRUE) {
      continue;
    }
    const bool connected = WiFi.status() == WL_CONNECTED;
    const uint32_t startedAt = millis();
    if (connected) {
      sendThingSpeak(reading);
    } else {
      Serial.println("[WIFI] Lost connection before POST. Reconnecting.");
      WiFi.reconnect();
    }
    const PostResult result = {connected, reading.fromEvent, startedAt, millis()};
    xQueueSend(results, &result, portMAX_DELAY);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIR_PIN, INPUT);
  pinMode(LED_PIN, OUTPUT);
  dht.setup(DHT_PIN, DHTesp::DHT22);
  readings = xQueueCreate(1, sizeof(Reading));
  results = xQueueCreate(1, sizeof(PostResult));
  workerReady = readings && results &&
                xTaskCreate(postWorker, "thingspeak", 8192, nullptr, 1, nullptr) == pdPASS;
  if (!workerReady) {
    Serial.println("[INIT] Could not start the HTTP task.");
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin("Wokwi-GUEST", "", 6);
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  scheduleStarted = millis();
  lastWifiAttempt = scheduleStarted;
  Serial.println("[CONFIG] Enter the ThingSpeak Write API key in Serial Monitor.");
}

void loop() {
  const bool motion = digitalRead(PIR_PIN) == HIGH;
  digitalWrite(LED_PIN, motion ? HIGH : LOW);
  if (motion && !previousMotion) {
    motionPending = true;
    Serial.println("[PIR] Rising edge queued.");
  }
  previousMotion = motion;
  readWriteKey();

  PostResult result;
  if (workerReady && xQueueReceive(results, &result, 0) == pdTRUE) {
    postInProgress = false;
    if (result.attempted) {
      hasPosted = true;
      lastPostStarted = result.startedAt;
      lastPostFinished = result.finishedAt;
    } else {
      motionPending = motionPending || result.fromEvent;
      lastWifiAttempt = result.finishedAt;
    }
  }

  if (!workerReady || !writeKey[0] || postInProgress) {
    return;
  }
  const uint32_t now = millis();
  const uint32_t lastCycle = hasPosted ? lastPostStarted : scheduleStarted;
  const bool periodicDue = now - lastCycle >= PERIOD_MS;
  const bool sendAllowed = !hasPosted || now - lastPostFinished >= MIN_POST_GAP_MS;
  if ((!periodicDue && !motionPending) || !sendAllowed) {
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiAttempt >= WIFI_RETRY_MS) {
      lastWifiAttempt = now;
      Serial.println("[WIFI] Disconnected. Skip POST and reconnect.");
      WiFi.reconnect();
    }
    return;
  }
  if (time(nullptr) < MIN_VALID_TIME) {
    if (!clockNoticeShown) {
      Serial.println("[TIME] Waiting for SNTP to validate the TLS certificate.");
      clockNoticeShown = true;
    }
    return;  // Wait for SNTP so TLS can verify the certificate dates.
  }
  if (waitForDht && now - lastDhtFailure < DHT_RETRY_MS) {
    return;
  }
  const TempAndHumidity data = dht.getTempAndHumidity();
  if (isnan(data.temperature) || isnan(data.humidity)) {
    waitForDht = true;
    lastDhtFailure = now;
    Serial.println("[DHT22] Invalid reading. Skip POST.");
    return;
  }
  waitForDht = false;

  // Preserve a short motion pulse even if PIR has fallen before the rate limit opens.
  Reading reading = {data.temperature, data.humidity, motionPending || motion,
                     motionPending, {}};
  memcpy(reading.writeKey, writeKey, sizeof(writeKey));
  if (xQueueSend(readings, &reading, 0) == pdTRUE) {
    postInProgress = true;
    motionPending = false;
  }
}
