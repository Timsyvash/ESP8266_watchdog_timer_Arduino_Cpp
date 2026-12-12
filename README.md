# ESP8266 Watchdog & Resilience Node (`ESP8266_watchdog_timer_Arduino_Cpp`)

Високостійкий IoT-вузол на базі **Wemos D1 mini (ESP8266)** з неблокуючою архітектурою на `millis()`, детектором мультискидання (`ESP_MultiResetDetector`), телеметрією надійності MQTT (MTTR, простій, відключення, відновлення, причина рестарту) та інтерактивним вебдашбордом на **Flask + Paho MQTT**.

---

## Основні можливості

* **Неблокуючий цикл (`millis()`):** жодних довгих `delay()` у `loop()`; стабільне опитування MQTT (`client.loop()`), інтервальна телеметрія та локальна індикація статусу через вбудований світлодіод (`LED_BUILTIN`).
* **Multi-Reset Detection (`ESP_MultiResetDetector`):** виявлення серії швидких перезавантажень (`MRD_TIMES = 3` у вікні `MRD_TIMEOUT = 10` сек) із фіксацією `mrd_triggered`.
* **Метрики стійкості MQTT (SRE-телеметрія):**
  * `disconnects` — кількість зафіксованих розривів MQTT;
  * `recoveries` — кількість успішних повторних підключень;
  * `fail_count` — кількість невдалих спроб підключення;
  * `downtime_ms` — сумарний час простою (включно з активним простоєм до відновлення);
  * `last_recovery_ms` — тривалість останнього відновлення;
  * `mttr_ms` — середній час відновлення (`totalRecoveryMs / mqttRecoveryCount`).
* **Діагностика та керування:**
  * читання `ESP.getResetReason()` та передача `reset_reason` у JSON-телеметрію (з екрануванням спецсимволів);
  * підтримка команд у топіку `d1-mini/cmd` (`ping` → `pong`, `reboot` та довільні команди);
  * симуляція/діагностика у Serial Monitor (`115200` бод): `d` — примусовий розрив MQTT, `r` — вивід статистики стійкості.
* **Вебпанель моніторингу (`dashboard.py`):**
  * картки стану вузла (`ONLINE`/`OFFLINE`, `IP`, `RSSI`, `Free Heap`, `Uptime`, `last_cmd`, `fw`, `Reset reason`) та метрик стійкості (`MRD triggered` включно);
  * відправка команд `Ping`, `Reboot` та власних команд із відстеженням статусу виконання;
  * журнал подій із фільтрацією (`Усі`, `Команди`, `Мережа`, `Ребути`), очищенням та експортом у `.json`.

---

## Архітектура та MQTT-топіки

* **Брокер MQTT:** `192.168.0.181:1883` (за замовчуванням у `main.cpp` та `dashboard.py`)
* **Топіки:**
  * `d1-mini/status` — LWT та статус вузла (`online` / `offline` / `updating`, `retain = true` для `online`/`offline`).
  * `d1-mini/cmd` — вхідні команди керування (`ping`, `reboot`, кастомні) та відповідь `pong`.
  * `d1-mini/telemetry` — JSON-пакети телеметрії кожні `2000` мс (буфер `PubSubClient` збільшено до `512` байт).

### Приклад JSON-телеметрії

```json
{
  "ip": "192.168.0.103",
  "rssi": -63,
  "free_heap": 47408,
  "heap_frag": 2,
  "uptime_ms": 64596,
  "last_cmd": "ping",
  "fw": "1.1.0-resin-prep",
  "reset_reason": "External System",
  "mrd_triggered": false,
  "disconnects": 0,
  "recoveries": 0,
  "fail_count": 0,
  "downtime_ms": 0,
  "last_recovery_ms": 0,
  "mttr_ms": 0
}
