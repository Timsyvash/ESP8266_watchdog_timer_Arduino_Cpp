#include <ESP8266WiFi.h>
#include <PubSubClient.h>

#if defined(ESP8266)
#define USE_LITTLEFS true
#define ESP_MRD_USE_LITTLEFS true
#define ESP_MRD_USE_SPIFFS false
#define ESP_MRD_USE_EEPROM false
#else
#error This code is intended to run on ESP8266!
#endif

#define MRD_TIMES 3
#define MRD_TIMEOUT 10
#define MRD_ADDRESS 0
#include <ESP_MultiResetDetector.h>

const char *ssid = "";
const char *password = "";
const char *mqtt_server = "";
const char *fw_version = "1.1.0-resin-prep";

const char *status_topic = "d1-mini/status";
const char *cmd_topic = "d1-mini/cmd";
const char *telemetry_topic = "d1-mini/telemetry";

const char *lwt_offline = "offline";
const char *lwt_online = "online";

WiFiClient espClient;
PubSubClient client(espClient);
MultiResetDetector *mrd = nullptr;

constexpr unsigned long RECONNECT_INTERVAL_MS = 5000;
constexpr unsigned long STATUS_LOG_INTERVAL_MS = 10000;
constexpr unsigned long TELEMETRY_INTERVAL_MS = 2000;

unsigned long lastReconnectAttempt = 0;
unsigned long lastStatusLogMs = 0;
unsigned long lastTelemetryMs = 0;

bool wasMqttConnected = false;
unsigned long mqttDownStartMs = 0;
unsigned long mqttDowntimeMs = 0;
unsigned long lastRecoveryMs = 0;
unsigned long mqttDisconnectCount = 0;
unsigned long mqttFailCount = 0;
bool everMqttConnected = false;
unsigned long bootMs = 0;
unsigned long initialConnectMs = 0;
unsigned long mqttRecoveryCount = 0;
unsigned long totalRecoveryMs = 0;

bool mrdTriggered = false;
String resetReason = "Unknown";
String lastCmd = "—";
bool pendingReboot = false;
unsigned long rebootAtMs = 0;

String sanitizeJsonString(const String &input)
{
  String out;
  out.reserve(input.length());
  for (size_t i = 0; i < input.length(); i++)
  {
    char c = input[i];
    if (c == '\\' || c == '"')
    {
      out += '\\';
      out += c;
    }
    else if (c == '\n' || c == '\r')
    {
      out += ' ';
    }
    else
    {
      out += c;
    }
  }
  return out;
}

unsigned long currentDowntimeMs(unsigned long now)
{
  unsigned long activeDown = (!client.connected() && mqttDownStartMs > 0 && now >= mqttDownStartMs)
                                 ? (now - mqttDownStartMs)
                                 : 0;
  return mqttDowntimeMs + activeDown;
}

unsigned long currentMttrMs()
{
  return (mqttRecoveryCount > 0) ? (totalRecoveryMs / mqttRecoveryCount) : 0;
}

void markMqttDisconnected(unsigned long now)
{
  if (wasMqttConnected)
  {
    wasMqttConnected = false;
    mqttDisconnectCount++;
  }
  if (everMqttConnected && mqttDownStartMs == 0)
  {
    mqttDownStartMs = now;
  }
}

void recordMqttRecovery(unsigned long now)
{
  if (!everMqttConnected)
  {
    everMqttConnected = true;
    initialConnectMs = (now >= bootMs) ? (now - bootMs) : 0;
    mqttDownStartMs = 0;
    wasMqttConnected = true;
    return;
  }

  if (mqttDownStartMs > 0)
  {
    unsigned long elapsed = (now >= mqttDownStartMs) ? (now - mqttDownStartMs) : 0;
    lastRecoveryMs = elapsed;
    mqttDowntimeMs += elapsed;
    totalRecoveryMs += elapsed;
    mqttRecoveryCount++;
    mqttDownStartMs = 0;
  }

  wasMqttConnected = true;
}

void publishTelemetry(unsigned long now)
{
  if (!client.connected())
  {
    return;
  }

  String safeResetReason = sanitizeJsonString(resetReason);
  String safeLastCmd = sanitizeJsonString(lastCmd);

  char payload[420];
  int len = snprintf(
      payload,
      sizeof(payload),
      "{\"ip\":\"%s\",\"rssi\":%d,\"free_heap\":%u,\"heap_frag\":%u,"
      "\"uptime_ms\":%lu,\"last_cmd\":\"%s\",\"fw\":\"%s\","
      "\"reset_reason\":\"%s\",\"mrd_triggered\":%s,"
      "\"disconnects\":%lu,\"recoveries\":%lu,\"fail_count\":%lu,"
      "\"downtime_ms\":%lu,\"last_recovery_ms\":%lu,\"mttr_ms\":%lu}",
      WiFi.localIP().toString().c_str(),
      WiFi.RSSI(),
      ESP.getFreeHeap(),
      ESP.getHeapFragmentation(),
      now - bootMs,
      safeLastCmd.c_str(),
      fw_version,
      safeResetReason.c_str(),
      mrdTriggered ? "true" : "false",
      mqttDisconnectCount,
      mqttRecoveryCount,
      mqttFailCount,
      currentDowntimeMs(now),
      lastRecoveryMs,
      currentMttrMs());

  if (len > 0 && len < (int)sizeof(payload))
  {
    client.publish(telemetry_topic, payload, false);
  }
}

void onMqttMessage(char *topic, byte *payload, unsigned int length)
{
  String msg;
  msg.reserve(length);
  for (unsigned int i = 0; i < length; i++)
  {
    msg += (char)payload[i];
  }
  msg.trim();

  if (msg.equalsIgnoreCase("pong"))
  {
    return;
  }

  lastCmd = msg;
  Serial.print("\n[MQTT CMD] Received: ");
  Serial.println(msg);

  if (msg.equalsIgnoreCase("ping"))
  {
    client.publish(cmd_topic, "pong", false);
    publishTelemetry(millis());
  }
  else if (msg.equalsIgnoreCase("reboot"))
  {
    pendingReboot = true;
    rebootAtMs = millis() + 200;
    publishTelemetry(millis());
  }
}

void printWifiInfo()
{
  wl_status_t status = WiFi.status();
  Serial.println();
  Serial.println("=== Wi-Fi / MRD Info ===");
  Serial.print("Wi-Fi status: ");
  Serial.print(status == WL_CONNECTED ? "CONNECTED" : "DISCONNECTED");
  Serial.print(" (");
  Serial.print((int)status);
  Serial.println(")");
  Serial.print("SSID: ");
  Serial.println(WiFi.SSID().length() ? WiFi.SSID() : "<none>");
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
  Serial.print("RSSI: ");
  Serial.print(WiFi.RSSI());
  Serial.println(" dBm");
  Serial.print("Reset reason: ");
  Serial.println(resetReason);
  Serial.print("MRD triggered: ");
  Serial.println(mrdTriggered ? "YES" : "NO");
  Serial.println("========================");
}

void printResilienceStats(unsigned long now)
{
  wl_status_t wifiStatus = WiFi.status();
  Serial.println();
  Serial.println("=== Resilience / MQTT Stats ===");
  Serial.print("Wi-Fi: ");
  Serial.print(wifiStatus == WL_CONNECTED ? "CONNECTED" : "DISCONNECTED");
  Serial.print(" | RSSI: ");
  Serial.print(WiFi.RSSI());
  Serial.print(" dBm | MRD triggered: ");
  Serial.println(mrdTriggered ? "YES" : "NO");
  Serial.print("Reset reason: ");
  Serial.println(resetReason);
  Serial.print("Initial connect (ms): ");
  Serial.print(initialConnectMs);
  Serial.print(" | Recoveries: ");
  Serial.print(mqttRecoveryCount);
  Serial.print(" | MTTR (ms): ");
  Serial.println(currentMttrMs());
  Serial.print("MQTT connected: ");
  Serial.print(client.connected() ? "YES" : "NO");
  Serial.print(" | state: ");
  Serial.println(client.state());
  Serial.print("Disconnects: ");
  Serial.print(mqttDisconnectCount);
  Serial.print(" | Failed attempts: ");
  Serial.println(mqttFailCount);
  Serial.print("Total downtime (ms): ");
  Serial.print(currentDowntimeMs(now));
  Serial.print(" | Last recovery (ms): ");
  Serial.println(lastRecoveryMs);
  Serial.println("===============================");
}

boolean reconnect(unsigned long now)
{
  String clientId = "ESP8266Client-" + String(ESP.getChipId(), HEX);
  Serial.print("Connecting MQTT to ");
  Serial.print(mqtt_server);
  Serial.print(" ... ");

  if (client.connect(clientId.c_str(), status_topic, 1, true, lwt_offline))
  {
    Serial.println("OK");
    client.publish(status_topic, lwt_online, true);
    client.subscribe(cmd_topic, 1);

    recordMqttRecovery(now);
    publishTelemetry(now);
    lastTelemetryMs = now;
    return true;
  }

  mqttFailCount++;
  Serial.print("failed, rc=");
  Serial.println(client.state());
  return false;
}

void handleSerialSimCommands(unsigned long now)
{
  while (Serial.available() > 0)
  {
    char c = (char)Serial.read();
    if (c == 'd')
    {
      Serial.println("\n[SIM] Forcing MQTT disconnect...");
      lastCmd = "sim:disconnect";
      client.disconnect();
      markMqttDisconnected(now);
      lastReconnectAttempt = now - RECONNECT_INTERVAL_MS;
    }
    else if (c == 'r')
    {
      printResilienceStats(now);
    }
  }
}

void runLocalFallbackLogic(unsigned long now)
{
  if (client.connected())
  {
    digitalWrite(LED_BUILTIN, LOW);
  }
  else
  {
    digitalWrite(LED_BUILTIN, ((now / 500) % 2 == 0) ? LOW : HIGH);
  }
}

void setup()
{
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);

  Serial.begin(115200);
  unsigned long serialWaitStart = millis();
  while (millis() - serialWaitStart < 200)
  {
    yield();
  }

  Serial.println();
  Serial.println("Booting ESP8266 resilience node...");

  resetReason = ESP.getResetReason();
  Serial.print("[BOOT] Reset reason: ");
  Serial.println(resetReason);

  mrd = new MultiResetDetector(MRD_TIMEOUT, MRD_ADDRESS);
  if (mrd != nullptr && mrd->detectMultiReset())
  {
    mrdTriggered = true;
    lastCmd = "mrd:detected";
    Serial.println("[MRD] Multi-reset detected within timeout window!");
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  client.setServer(mqtt_server, 1883);
  client.setCallback(onMqttMessage);
  client.setKeepAlive(10);
  client.setBufferSize(512);

  bootMs = millis();
}

void loop()
{
  unsigned long now = millis();

  if (mrd != nullptr)
  {
    mrd->loop();
  }

  runLocalFallbackLogic(now);
  handleSerialSimCommands(now);

  if (pendingReboot && now >= rebootAtMs)
  {
    Serial.println("\n[CMD] Rebooting ESP8266...");
    ESP.restart();
  }

  static bool wifiLogged = false;
  if (WiFi.status() != WL_CONNECTED)
  {
    wifiLogged = false;
    return;
  }

  if (!wifiLogged)
  {
    wifiLogged = true;
    printWifiInfo();
    lastStatusLogMs = now;
  }

  if (now - lastStatusLogMs >= STATUS_LOG_INTERVAL_MS)
  {
    lastStatusLogMs = now;
    printResilienceStats(now);
  }

  if (!client.connected())
  {
    markMqttDisconnected(now);

    if (now - lastReconnectAttempt >= RECONNECT_INTERVAL_MS)
    {
      lastReconnectAttempt = now;
      reconnect(now);
    }
  }
  else
  {
    if (!wasMqttConnected)
    {
      recordMqttRecovery(now);
    }

    if (now - lastTelemetryMs >= TELEMETRY_INTERVAL_MS)
    {
      lastTelemetryMs = now;
      publishTelemetry(now);
    }

    client.loop();
  }
}
