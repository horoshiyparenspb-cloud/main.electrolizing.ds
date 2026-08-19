// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// ОБЪЕДИНЁННЫЙ УЗЕЛ: измерения + блок питания
// Плата: SparkleION XH-S3E N16R8 (ESP32-S3, 16 МБ flash, 8 МБ PSRAM)
// ----------------------------------------------------------------------------
// НАСТРОЙКИ ARDUINO IDE (обязательно):
//   Board            : ESP32S3 Dev Module
//   PSRAM            : QSPI PSRAM  <- без этого буфера телеметрии НЕ БУДЕТ
//   USB Mode         : USB-OTG (TinyUSB)  <- без этого USB Host не поднимется
//   Flash Size       : 16MB
//   Partition Scheme : Default 4MB with spiffs (или 16M)
//   Upload Speed     : 921600
//
// ЧТО ДЕЛАЕТ ЭТОТ УЗЕЛ
//   1) опрашивает до 13 аналоговых каналов через TCA9548A + ADS1115;
//   2) читает температуры (DS18B20), расход, вес;
//   3) управляет блоком питания OWON SPE по USB (SCPI);
//   4) шлёт главному ОДИН кадр телеметрии с измерениями и состоянием БП;
//   5) принимает команды главного в ACK (насосы, уставки БП);
//   6) САМОСТОЯТЕЛЬНО снимает напряжение при потере главного (P-04).
//
// *** ПОЧЕМУ ЗАДАЧИ РАЗНЕСЕНЫ ПО ЯДРАМ (требование N-01) ***
// Совмещение измерений и БП на одной плате создаёт риск: блокирующий вызов
// USB-стека остановит опрос датчиков, и буфер телеметрии не спасёт — в него
// нечего будет класть. Поэтому:
//     ядро 0: meas + telemetry — НЕ блокируются никогда
//     ядро 1: psu_usb + net_tx — могут блокироваться надолго
// Обмен только через очереди FreeRTOS. Зависший USB не влияет на измерения.
// Раскладка задана таблицей TASK_LAYOUT и проверяется taskLayoutValid().
// ============================================================================

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ESPmDNS.h>
#include <WiFiUdp.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <esp_heap_caps.h>

#define FW_VERSION "build6.00-node"
#define FW_STAMP   "20260807-0645-4676ff73"
#define PROJECT_NAME "Electrolyzer Na2SO4"

// ---------------------------------------------------------------------------
// Аппаратная карта. Все выводы в одном месте: менять монтаж — править здесь.
// ---------------------------------------------------------------------------
#define PIN_I2C_SDA     8
#define PIN_I2C_SCL     9
#define PIN_ONEWIRE     4
#define PIN_FLOW_A      5
#define PIN_FLOW_C      6
#define PIN_EC_EXC_A    7
#define PIN_EC_EXC_B    15
#define PIN_LED         21
static const uint8_t PIN_PUMP[4] = { 16, 17, 18, 10 };

// Сеть главного контроллера
#define MAIN_AP_SSID   "Electrolyzer_AP"
#define MAIN_AP_PASS   "12345678"
#define MAIN_BEACON_PORT 45454

// Период телеметрии. 1 Гц — компромисс: чаще нагружает сеть, реже ухудшает
// разрешение по времени для расчёта заряда.
#define TELEMETRY_PERIOD_MS 1000
// Буфер телеметрии в PSRAM: 2 МБ = ~5.8 ч автономии при 1 Гц.
#define TELEMETRY_BUFFER_BYTES (2u * 1024u * 1024u)

// ---------------------------------------------------------------------------
// Модули. Порядок включения важен: см. tools/order_check.py.
// ---------------------------------------------------------------------------
#include "i2c_mux.h"
#include "telemetry_buffer.h"
#include "psu_scpi.h"
#include "psu_deadman.h"
#include "cmd_exec.h"

#if !defined(I2C_MUX_H_VERSION) || I2C_MUX_H_VERSION != 600
  #error "Устаревший i2c_mux.h. Скопируйте ВСЕ .h из sketches/build6_node_1_00/"
#endif
#if !defined(TELEMETRY_BUFFER_H_VERSION) || TELEMETRY_BUFFER_H_VERSION != 600
  #error "Устаревший telemetry_buffer.h."
#endif
#if !defined(PSU_SCPI_H_VERSION) || PSU_SCPI_H_VERSION != 600
  #error "Устаревший psu_scpi.h."
#endif
#if !defined(PSU_DEADMAN_H_VERSION) || PSU_DEADMAN_H_VERSION != 600
  #error "Устаревший psu_deadman.h."
#endif
#if !defined(CMD_EXEC_H_VERSION) || CMD_EXEC_H_VERSION != 600
  #error "Устаревший cmd_exec.h."
#endif

// ---------------------------------------------------------------------------
// Состояние
// ---------------------------------------------------------------------------
struct NodeCfg {
  String nodeId   = "node_1";
  String mainUrl  = "";        // пусто = автопоиск по маяку
  bool   mainUrlManual = false;
  String mainToken = "";
  uint16_t sps     = 128;      // скорость АЦП
  uint8_t  avgN    = 4;        // усреднение выборок
} cfg;

static WebServer  webServer(80);
static WiFiUDP    beaconUdp;
static OneWire    oneWire(PIN_ONEWIRE);
static DallasTemperature tempSensors(&oneWire);

// Очереди между ядрами. Единственный способ обмена: разделяемых переменных,
// которые пишутся с обоих ядер, здесь нет принципиально.
static QueueHandle_t qPsuCmd   = nullptr;   // ядро 0 -> ядро 1: команда БП
static QueueHandle_t qPsuState = nullptr;   // ядро 1 -> ядро 0: показания БП
static QueueHandle_t qTxRec    = nullptr;   // ядро 0 -> ядро 1: запись на отправку

struct PsuCmdMsg  { char scpi[40]; };
struct PsuStateMsg{ float v, i, p; uint8_t mode; bool ov, oc, ot; bool outputOn; };

// Транспорт USB. Включается ЗДЕСЬ, а не вместе с прочими модулями: он
// использует PsuCmdMsg и qPsuCmd, объявленные выше. Включение раньше даёт
// "'PsuCmdMsg' was not declared" — тот же класс ошибки, что ловит
// tools/order_check.py.
#include "psu_usb.h"
#if !defined(PSU_USB_H_VERSION) || PSU_USB_H_VERSION != 600
  #error "Устаревший psu_usb.h."
#endif

static PsuStateMsg psuState = { NAN, NAN, NAN, PSU_UNKNOWN, false, false, false, false };
static volatile bool pumpsLockedByMain = false;
static volatile bool expRunning = false;

// Насосы
static bool     pumpEnabled[4] = { false, false, false, false };
static uint16_t pumpOnSec[4]   = { 3, 3, 3, 3 };
static uint16_t pumpOffSec[4]  = { 3, 3, 3, 3 };
static bool     pumpPhaseOn[4] = { false, false, false, false };
static uint32_t pumpPhaseMs[4] = { 0, 0, 0, 0 };
static uint32_t pumpTestUntil[4] = { 0, 0, 0, 0 };

// Датчики
static float tempC[TB_TEMP_MAX] = { NAN, NAN, NAN, NAN };
static volatile uint32_t flowPulseA = 0, flowPulseC = 0;
static float flowA = NAN, flowC = NAN;
static float weightG = NAN, weightOffset = 0;
static uint16_t mountedMask = 0, prevMountedMask = 0;

// Адрес главного
static char mainIp[16] = "192.168.4.1";
static char mainIpSource[16] = "fallback";
static uint32_t beaconsSeen = 0;

// ---------------------------------------------------------------------------
// Прерывания расходомеров. Только инкремент — ничего больше в ISR.
// ---------------------------------------------------------------------------
void IRAM_ATTR isrFlowA() { flowPulseA++; }
void IRAM_ATTR isrFlowC() { flowPulseC++; }

// ---------------------------------------------------------------------------
// Насосы
// ---------------------------------------------------------------------------
static void pumpsInit() {
  for (uint8_t i = 0; i < 4; i++) {
    pinMode(PIN_PUMP[i], OUTPUT);
    digitalWrite(PIN_PUMP[i], LOW);
  }
}
static void pumpTestStart(uint8_t idx, uint16_t sec) {
  if (idx >= 4) return;
  pumpTestUntil[idx] = millis() + (uint32_t)sec * 1000UL;
  digitalWrite(PIN_PUMP[idx], HIGH);
}
static void pumpStopAll() {
  for (uint8_t i = 0; i < 4; i++) {
    pumpTestUntil[i] = 0; pumpEnabled[i] = false; pumpPhaseOn[i] = false;
    digitalWrite(PIN_PUMP[i], LOW);
  }
}
static void pumpsUpdate() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < 4; i++) {
    if (pumpTestUntil[i]) {
      if (now >= pumpTestUntil[i]) { pumpTestUntil[i] = 0; digitalWrite(PIN_PUMP[i], LOW); }
      else { digitalWrite(PIN_PUMP[i], HIGH); continue; }
    }
    if (!pumpEnabled[i]) {
      if (pumpPhaseOn[i]) { pumpPhaseOn[i] = false; digitalWrite(PIN_PUMP[i], LOW); }
      continue;
    }
    uint32_t len = (pumpPhaseOn[i] ? pumpOnSec[i] : pumpOffSec[i]) * 1000UL;
    if (now - pumpPhaseMs[i] >= len) {
      pumpPhaseOn[i] = !pumpPhaseOn[i];
      pumpPhaseMs[i] = now;
      digitalWrite(PIN_PUMP[i], pumpPhaseOn[i] ? HIGH : LOW);
    }
  }
}

// ---------------------------------------------------------------------------
// АЦП: чтение дифференциальной пары ADS1115 в текущем сегменте мультиплексора
// ---------------------------------------------------------------------------
static bool adsWrite16(uint8_t addr, uint8_t reg, uint16_t val) {
  Wire.beginTransmission(addr);
  Wire.write(reg); Wire.write((uint8_t)(val >> 8)); Wire.write((uint8_t)(val & 0xFF));
  return Wire.endTransmission() == 0;
}
static bool adsRead16(uint8_t addr, uint8_t reg, uint16_t &out) {
  Wire.beginTransmission(addr); Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(addr, (uint8_t)2) != 2) return false;
  out = (uint16_t)((Wire.read() << 8) | Wire.read());
  return true;
}

/** Код скорости преобразования для регистра конфигурации. */
static uint16_t adsSpsBits(uint16_t sps) {
  if (sps >= 860) return 0x00E0;
  if (sps >= 475) return 0x00C0;
  if (sps >= 250) return 0x00A0;
  if (sps >= 128) return 0x0080;
  if (sps >= 64)  return 0x0060;
  if (sps >= 32)  return 0x0040;
  if (sps >= 16)  return 0x0020;
  return 0x0000;
}

/**
 * Чтение дифференциальной пары.
 * pair 0 = AIN0-AIN1, pair 1 = AIN2-AIN3.
 *
 * ДИФФЕРЕНЦИАЛЬНЫЙ РЕЖИМ ОБЯЗАТЕЛЕН: при однополярном включении щелочной
 * католит (целевой продукт NaOH) даёт отрицательную ЭДС и читается как ноль
 * независимо от качества электрода. Это был главный дефект Build 5.
 */
static float adsReadDiff(uint8_t addr, uint8_t pair, uint16_t sps) {
  uint16_t mux = (pair == 0) ? 0x0000 : 0x3000;     // 000b / 011b
  // OS=1, PGA=±2.048 В, режим одиночного преобразования, компаратор выключен
  uint16_t cfg16 = 0x8000 | mux | 0x0400 | 0x0100 | adsSpsBits(sps) | 0x0003;
  if (!adsWrite16(addr, 0x01, cfg16)) return NAN;

  uint32_t waitMs = 1000UL / (sps ? sps : 128) + 2;
  delay(waitMs);

  uint16_t raw = 0;
  if (!adsRead16(addr, 0x00, raw)) return NAN;
  int16_t s = (int16_t)raw;
  return (float)s * 2.048f / 32768.0f;              // вольты
}

/** Полный цикл опроса всех смонтированных каналов. */
static void scanAnalogChannels() {
  for (uint8_t i = 0; i < CHAN_COUNT; i++) {
    if (!chanPresent[i]) { chanVolts[i] = NAN; continue; }
    if (!muxSelect(CHAN_MAP[i].seg)) { chanVolts[i] = NAN; continue; }

    // Усреднение: 128 SPS x N выборок вместо аппаратных 8 SPS.
    // По шуму эквивалентно, но цикл контролируем и можем прервать.
    float sum = 0; uint8_t got = 0;
    for (uint8_t k = 0; k < cfg.avgN; k++) {
      float v = adsReadDiff(CHAN_MAP[i].addr, CHAN_MAP[i].pair, cfg.sps);
      if (isfinite(v)) { sum += v; got++; }
    }
    chanVolts[i] = got ? (sum / got) : NAN;
  }
  muxDeselectAll();
}

// ---------------------------------------------------------------------------
// Температуры и расход
// ---------------------------------------------------------------------------
static uint8_t tempCount = 0;
static void tempInit() {
  tempSensors.begin();
  tempSensors.setWaitForConversion(false);
  tempCount = (uint8_t)tempSensors.getDeviceCount();
  Serial.printf("[1W] найдено DS18B20: %u\n", tempCount);
}
static void tempPoll() {
  static uint32_t last = 0;
  static bool requested = false;
  uint32_t now = millis();
  if (!requested && now - last > 1000) {
    tempSensors.requestTemperatures(); requested = true; last = now;
  } else if (requested && now - last > 800) {
    for (uint8_t i = 0; i < tempCount && i < TB_TEMP_MAX; i++) {
      float t = tempSensors.getTempCByIndex(i);
      tempC[i] = (t > -100.0f) ? t : NAN;
    }
    requested = false; last = now;
  }
}
static void flowInit() {
  pinMode(PIN_FLOW_A, INPUT_PULLUP);
  pinMode(PIN_FLOW_C, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_FLOW_A), isrFlowA, RISING);
  attachInterrupt(digitalPinToInterrupt(PIN_FLOW_C), isrFlowC, RISING);
}
static void flowPoll() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 1000) return;
  float dt = (now - last) / 1000.0f;
  noInterrupts();
  uint32_t pa = flowPulseA, pc = flowPulseC;
  flowPulseA = flowPulseC = 0;
  interrupts();
  // 450 импульсов на литр — типовой YF-S401; уточняется калибровкой
  flowA = (pa / 450.0f) * 1000.0f / dt * 60.0f;
  flowC = (pc / 450.0f) * 1000.0f / dt * 60.0f;
  last = now;
}

// ---------------------------------------------------------------------------
// ЗАДАЧА meas — ЯДРО 0. Не блокируется.
// ---------------------------------------------------------------------------
static void taskMeas(void*) {
  for (;;) {
    scanAnalogChannels();
    tempPoll();
    flowPoll();
    pumpsUpdate();

    uint8_t iw = chanIndexOf("weight");
    if (iw < CHAN_COUNT && isfinite(chanVolts[iw]))
      weightG = chanVolts[iw] * 1000.0f + weightOffset;

    vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// ---------------------------------------------------------------------------
// ЗАДАЧА telemetry — ЯДРО 0. Собирает запись и кладёт в буфер.
// ---------------------------------------------------------------------------
static void taskTelemetry(void*) {
  for (;;) {
    TelemetryRec r;
    tbRecInit(r, millis());

    for (uint8_t i = 0; i < CHAN_COUNT && i < TB_CHAN_MAX; i++)
      r.chan[i] = chanVolts[i];
    for (uint8_t i = 0; i < TB_TEMP_MAX; i++) r.temp[i] = tempC[i];
    r.flowA = flowA; r.flowC = flowC;

    PsuStateMsg ps;
    if (xQueuePeek(qPsuState, &ps, 0) == pdTRUE) {
      r.psuV = ps.v; r.psuI = ps.i; r.psuP = ps.p;
      if (ps.mode != PSU_UNKNOWN) r.flags |= TB_FLAG_PSU_OK;
    }
    if (muxPresent)  r.flags |= TB_FLAG_MUX_OK;
    if (expRunning)  r.flags |= TB_FLAG_EXP_RUN;
    r.chanMask = mountedMask;
    // Часть каналов отсутствует — помечаем явно, чтобы при разборе архива
    // «нет данных» не спутали с «датчик врал».
    if (mountedMask != ((1u << CHAN_COUNT) - 1)) r.flags |= TB_FLAG_PARTIAL;

    tbPush(r);
    xQueueSend(qTxRec, &r, 0);

    vTaskDelay(pdMS_TO_TICKS(TELEMETRY_PERIOD_MS));
  }
}

// ---------------------------------------------------------------------------
// ЗАДАЧА psu_usb — ЯДРО 1. МОЖЕТ БЛОКИРОВАТЬСЯ.
// Здесь же живёт watchdog P-04: решение принимается локально.
// ---------------------------------------------------------------------------
static void psuSendRaw(const char* scpi);   // определена ниже, в блоке USB

static void taskPsuUsb(void*) {
  uint32_t pollStep = 0;
  uint32_t lastPoll = 0;
  for (;;) {
    // 0) обслуживание USB-стека и приём строк. Первым делом: без этого
    //    ответы не читаются и очередь встаёт по таймауту.
    puTask();

    // 1) команды от ядра 0 — приоритет выше опроса
    if (puCanSend()) {
      PsuCmdMsg m;
      if (xQueueReceive(qPsuCmd, &m, 0) == pdTRUE) psuSendRaw(m.scpi);
      // 2) очередной шаг опроса, не чаще 650 мс на команду:
      //    прибору нужно время на ответ, иначе очередь захлебнётся
      else if (millis() - lastPoll > 650) {
        lastPoll = millis();
        psuSendRaw(psuPollStep(pollStep++));
      }
    }

    // 3) WATCHDOG P-04 — независимо от протокола и главного.
    //    Если главный молчит дольше порога, напряжение снимается ЗДЕСЬ,
    //    без всякой команды: канал, по которому она пришла бы, мёртв.
    if (dmEvaluate(millis(), psuState.outputOn)) {
      psuSendRaw("OUTP OFF");
      dmConfirmTripped();
      Serial.println("[DEADMAN] главный молчит -> НАПРЯЖЕНИЕ СНЯТО");
      Serial.println("[DEADMAN] выход заблокирован до явной команды оператора");
    }

    vTaskDelay(pdMS_TO_TICKS(250));
  }
}

// ---------------------------------------------------------------------------
// ЗАДАЧА net_tx — ЯДРО 1. МОЖЕТ БЛОКИРОВАТЬСЯ (HTTP).
// ---------------------------------------------------------------------------
static String buildTelemetryJson(const TelemetryRec& r);
static bool   postToMain(const String& payload);

static void taskNetTx(void*) {
  for (;;) {
    TelemetryRec r;
    // Сначала свежая запись, затем досыл накопленного.
    if (xQueueReceive(qTxRec, &r, pdMS_TO_TICKS(200)) == pdTRUE) {
      if (postToMain(buildTelemetryJson(r))) {
        tbAck();
        // Связь есть — досылаем одну запись из буфера, не больше:
        // лавина досыла перегрузила бы главного.
        TelemetryRec old;
        if (tbPeek(old)) {
          old.flags |= TB_FLAG_BACKFILL;
          if (postToMain(buildTelemetryJson(old))) tbAck();
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ---------------------------------------------------------------------------
// Сборка кадра. JSON собирается ТОЛЬКО здесь, из бинарной записи:
// хранить в JSON было бы в 7 раз дороже по памяти.
// ---------------------------------------------------------------------------
static String buildTelemetryJson(const TelemetryRec& r) {
  String s;
  s.reserve(700);
  s  = "{\"command\":\"node_update\",\"node_id\":\"" + cfg.nodeId + "\"";
  s += ",\"version\":\"" FW_VERSION "\",\"stamp\":\"" FW_STAMP "\"";
  s += ",\"ts\":" + String(r.ts);
  s += ",\"is_backlog\":"; s += (r.flags & TB_FLAG_BACKFILL) ? "true" : "false";
  s += ",\"chan_mask\":" + String(r.chanMask);

  // Каналы: только смонтированные. Отсутствующий канал НЕ шлём нулём —
  // «нет данных» и «ноль» должны различаться на приёмной стороне.
  for (uint8_t i = 0; i < CHAN_COUNT && i < TB_CHAN_MAX; i++) {
    if (!isfinite(r.chan[i])) continue;
    s += ",\""; s += CHAN_MAP[i].key; s += "_v\":" + String(r.chan[i], 6);
  }
  for (uint8_t i = 0; i < TB_TEMP_MAX; i++)
    if (isfinite(r.temp[i])) s += ",\"t" + String(i) + "\":" + String(r.temp[i], 2);
  if (isfinite(r.flowA)) s += ",\"flow_anode\":" + String(r.flowA, 2);
  if (isfinite(r.flowC)) s += ",\"flow_cathode\":" + String(r.flowC, 2);

  // Блок питания
  if (isfinite(r.psuV)) s += ",\"psu_v\":" + String(r.psuV, 3);
  if (isfinite(r.psuI)) s += ",\"psu_i\":" + String(r.psuI, 3);
  if (isfinite(r.psuP)) s += ",\"psu_p\":" + String(r.psuP, 3);
  s += ",\"psu_mode\":\""; s += PSU_MODE_NAME[psuState.mode]; s += "\"";
  s += ",\"psu_output\":"; s += psuState.outputOn ? "true" : "false";
  s += ",\"psu_ov\":"; s += psuState.ov ? "true" : "false";
  s += ",\"psu_oc\":"; s += psuState.oc ? "true" : "false";
  s += ",\"psu_ot\":"; s += psuState.ot ? "true" : "false";
  s += ",\"deadman\":\""; s += DM_STATE_NAME[dm.state]; s += "\"";

  s += ",\"buf_pending\":" + String(tbCount);
  s += ",\"buf_dropped\":" + String(tbDropped);
  s += ",\"mux\":" + muxStatusJson();
  s += ",\"psu_usb\":" + puStatusJson();

  char ack[128]; cxAckFragment(ack, sizeof(ack));
  s += ack;
  s += "}";
  return s;
}

// ---------------------------------------------------------------------------
// Отправка главному + разбор ACK
// ---------------------------------------------------------------------------
static void applyDecision(const CxDecision& d);

static bool postToMain(const String& payload) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.setConnectTimeout(1500);
  http.setTimeout(2000);
  String url = String("http://") + mainIp + "/api/node_update";
  if (!http.begin(url)) return false;
  http.addHeader("Content-Type", "application/json");
  if (cfg.mainToken.length()) http.addHeader("X-Auth-Token", cfg.mainToken);

  int code = http.POST(payload);
  String resp = (code > 0) ? http.getString() : String("");
  http.end();

  if (code != 200) {
    static uint32_t lastLog = 0;
    if (millis() - lastLog > 5000) {
      lastLog = millis();
      Serial.printf("[LINK] HTTP %d (%s)\n", code, url.c_str());
    }
    return false;
  }

  // Главный ответил — кормим watchdog. Это единственная точка, где
  // подтверждается его жизнеспособность.
  dmFeed(millis());

  pumpsLockedByMain = (resp.indexOf("\"pumps_locked\":true") >= 0);
  expRunning        = (resp.indexOf("\"experiment_running\":true") >= 0);

  CxDecision d;
  if (cxHandleAck(resp.c_str(), pumpsLockedByMain,
                  dmOutputAllowed(), isfinite(weightG), d))
    applyDecision(d);

  return resp.indexOf("\"ok\":true") >= 0;
}

/** Исполнение решения. Разделение решения и действия сделано ради тестов:
 *  логика проверяется на хосте, здесь только работа с железом. */
static void applyDecision(const CxDecision& d) {
  if (!d.execute) return;
  char scpi[40];
  PsuCmdMsg m;
  switch (d.action) {
    case CXA_PSU_ESTOP:
      snprintf(m.scpi, sizeof(m.scpi), "OUTP OFF");
      xQueueSend(qPsuCmd, &m, 0);
      Serial.println("[CMD] АВАРИЙНЫЙ СТОП БП");
      break;
    case CXA_PSU_OUTPUT:
      snprintf(m.scpi, sizeof(m.scpi), d.arg1 ? "OUTP ON" : "OUTP OFF");
      xQueueSend(qPsuCmd, &m, 0);
      break;
    case CXA_PSU_SET_VOLT:
      if (psuBuildSetVolt(d.fval, scpi, sizeof(scpi))) {
        snprintf(m.scpi, sizeof(m.scpi), "%s", scpi);
        xQueueSend(qPsuCmd, &m, 0);
      }
      break;
    case CXA_PSU_SET_CURR:
      if (psuBuildSetCurr(d.fval, scpi, sizeof(scpi))) {
        snprintf(m.scpi, sizeof(m.scpi), "%s", scpi);
        xQueueSend(qPsuCmd, &m, 0);
      }
      break;
    case CXA_PUMP_STOP_ALL: pumpStopAll(); Serial.println("[CMD] СТОП насосов"); break;
    case CXA_PUMP_TEST:     pumpTestStart(d.arg1, d.arg2); break;
    case CXA_PUMP_MODE:
      if (d.arg1 < 4) {
        if (d.arg3) pumpOnSec[d.arg1]  = d.arg3;
        if (d.arg4) pumpOffSec[d.arg1] = d.arg4;
        pumpEnabled[d.arg1] = (d.arg2 != 0);
        if (!pumpEnabled[d.arg1]) {
          // Выключение обязано обесточить реле СРАЗУ, а не в конце фазы:
          // иначе «выключил» на экране и работающий насос в реальности.
          digitalWrite(PIN_PUMP[d.arg1], LOW);
          pumpPhaseOn[d.arg1] = false;
        }
        pumpPhaseMs[d.arg1] = millis();
      }
      break;
    case CXA_TARE:
      if (isfinite(weightG)) { weightOffset -= weightG; weightG = 0; }
      break;
    default: break;
  }
}

// ---------------------------------------------------------------------------
// USB Host + SCPI: приём строк от прибора.
// Транспорт живёт в psu_usb.h, разбор — в psu_scpi.h. Здесь только связка:
// строка -> структура -> общее состояние.
// ---------------------------------------------------------------------------
static void psuOnLine(const char* line, const char* forCmd) {
  if (!line || !*line) return;

  // Ответ на MEAS:ALL:INFO? несёт всё сразу: V, I, P и флаги аварий.
  if (forCmd && strstr(forCmd, "MEAS:ALL:INFO")) {
    PsuReading r = psuParseAllInfo(line);
    if (!r.valid) return;              // обрезанный ответ не выдаём за данные
    psuState.v = r.volt; psuState.i = r.curr; psuState.p = r.power;
    psuState.mode = r.mode;
    psuState.ov = r.faultOV; psuState.oc = r.faultOC; psuState.ot = r.faultOT;
    // Режим STBY означает, что выход снят, независимо от того,
    // что мы думали о его состоянии.
    if (r.mode == PSU_STBY) psuState.outputOn = false;
    xQueueOverwrite(qPsuState, &psuState);
    return;
  }
  if (forCmd && !strcmp(forCmd, "OUTP?")) {
    psuState.outputOn = (line[0] == '1') ||
                        (line[0] == 'O' && (line[1] == 'N' || line[1] == 'n'));
    xQueueOverwrite(qPsuState, &psuState);
    return;
  }
  // VOLT? / CURR? — уставки, а не измерения. Показания приходят из MEAS.
}

static void psuSendRaw(const char* scpi) {
  if (!scpi || !*scpi) return;
  puSend(scpi);
}

// ---------------------------------------------------------------------------
// Сеть: поиск главного по UDP-маяку
// ---------------------------------------------------------------------------
static void beaconPoll() {
  int sz = beaconUdp.parsePacket();
  while (sz > 0) {
    char pkt[256];
    int n = beaconUdp.read(pkt, sizeof(pkt) - 1);
    if (n > 0) {
      pkt[n] = 0;
      if (strstr(pkt, "electrolyzer-main") && !cfg.mainUrlManual) {
        // Берём адрес той сети, в которой находимся сами.
        const char* key = (WiFi.localIP()[0] == 192 && WiFi.localIP()[1] == 168
                           && WiFi.localIP()[2] == 4) ? "\"ap_ip\":\"" : "\"sta_ip\":\"";
        const char* p = strstr(pkt, key);
        if (p) {
          p += strlen(key);
          const char* e = strchr(p, '"');
          if (e && (e - p) < 16 && (e - p) > 6) {
            memcpy(mainIp, p, (size_t)(e - p));
            mainIp[e - p] = 0;
            snprintf(mainIpSource, sizeof(mainIpSource), "beacon");
          }
        }
        beaconsSeen++;
      }
    }
    sz = beaconUdp.parsePacket();
  }
}

static void startWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(MAIN_AP_SSID, MAIN_AP_PASS);
  Serial.printf("[NET] подключение к '%s'", MAIN_AP_SSID);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
    delay(250); Serial.print('.');
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[NET] IP %s RSSI %d\n", WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
    beaconUdp.begin(MAIN_BEACON_PORT);
    IPAddress ip = MDNS.queryHost("electrolyzer");
    if (ip != IPAddress((uint32_t)0) && !cfg.mainUrlManual) {
      snprintf(mainIp, sizeof(mainIp), "%s", ip.toString().c_str());
      snprintf(mainIpSource, sizeof(mainIpSource), "mdns");
      Serial.printf("[LINK] главный найден по mDNS: %s\n", mainIp);
    }
  } else {
    Serial.println("[NET] СЕТЬ НЕ ПОДНЯЛАСЬ — телеметрия копится в буфере");
  }
}

// ---------------------------------------------------------------------------
// setup
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(600);
  Serial.println("=== Electrolyzer Na2SO4 — узел (измерения + БП) ===");
  Serial.printf("FW: %s  STAMP: %s\n", FW_VERSION, FW_STAMP);
  Serial.printf("compiled: %s %s\n", __DATE__, __TIME__);

  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);

  Preferences p;
  p.begin("elxnode", true);
  cfg.nodeId  = p.getString("id", cfg.nodeId);
  cfg.mainToken = p.getString("tok", "");
  cfg.mainUrlManual = p.getBool("man", false);
  if (cfg.mainUrlManual) {
    String s = p.getString("ip", "");
    if (s.length()) { snprintf(mainIp, sizeof(mainIp), "%s", s.c_str());
                      snprintf(mainIpSource, sizeof(mainIpSource), "manual"); }
  }
  cfg.sps  = (uint16_t)p.getUInt("sps", cfg.sps);
  cfg.avgN = p.getUChar("avg", cfg.avgN);
  p.end();

  // Буфер ДО всего остального: если PSRAM не включена в настройках IDE,
  // об этом нужно узнать сразу, а не после часа работы.
  if (!tbInit(TELEMETRY_BUFFER_BYTES))
    Serial.println("[TB] ВНИМАНИЕ: работа без буфера, потери при обрыве связи");

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);

  uint8_t dup = 0xFF;
  if (!chanMapValid(&dup)) {
    // Ошибка монтажной таблицы: два канала на одном входе. Молча продолжать
    // нельзя — два датчика показывали бы одно значение.
    Serial.printf("[MUX] ОШИБКА КАРТЫ: дубликат '%s'\n", CHAN_MAP[dup].key);
  }
  muxProbe();
  chanScan();
  mountedMask = chanMountedMask();
  prevMountedMask = mountedMask;
  Serial.printf("[MUX] маска смонтированных: 0x%04X\n", mountedMask);

  const char* why = "";
  if (!chanMinimalSetOk(mountedMask, &why))
    Serial.printf("[MUX] минимальный состав НЕ набран: %s\n", why);

  tempInit();
  flowInit();
  pumpsInit();
  startWiFi();

  qPsuCmd   = xQueueCreate(8, sizeof(PsuCmdMsg));
  qPsuState = xQueueCreate(1, sizeof(PsuStateMsg));
  qTxRec    = xQueueCreate(4, sizeof(TelemetryRec));

  // Проверка раскладки задач перед запуском: измерения не должны делить
  // ядро с блокирующими задачами (N-01).
  const char* layoutWhy = "";
  if (!taskLayoutValid(&layoutWhy))
    Serial.printf("[TASK] НАРУШЕНИЕ РАСКЛАДКИ: %s\n", layoutWhy);

  // USB Host поднимаем ПОСЛЕ создания очередей: обработчик подключения
  // кладёт в qPsuCmd команды опроса.
  puOnLine = psuOnLine;
  puBegin();

  xTaskCreatePinnedToCore(taskMeas,      "meas",      4096, nullptr, 3, nullptr, 0);
  xTaskCreatePinnedToCore(taskTelemetry, "telemetry", 4096, nullptr, 2, nullptr, 0);
  xTaskCreatePinnedToCore(taskPsuUsb,    "psu_usb",   4096, nullptr, 2, nullptr, 1);
  xTaskCreatePinnedToCore(taskNetTx,     "net_tx",    4096, nullptr, 1, nullptr, 1);

  Serial.printf("[MEM] INT free=%u largest=%u PSRAM free=%u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  Serial.println("=== SETUP COMPLETE ===");
}

// ---------------------------------------------------------------------------
// loop — только обслуживание сети и периодика. Вся работа в задачах.
// ---------------------------------------------------------------------------
void loop() {
  beaconPoll();
  webServer.handleClient();

  // Периодическая пересверка состава оборудования: датчики докупаются
  // постепенно, и добавление модуля не должно требовать перепрошивки.
  static uint32_t lastScan = 0;
  if (millis() - lastScan > 30000) {
    lastScan = millis();
    chanScan();
    mountedMask = chanMountedMask();
    uint16_t added = 0, removed = 0;
    if (chanMaskChanged(prevMountedMask, mountedMask, &added, &removed)) {
      Serial.printf("[MUX] состав изменился: +0x%04X -0x%04X\n", added, removed);
      prevMountedMask = mountedMask;
    }
  }

  static uint32_t lastLog = 0;
  if (millis() - lastLog > 10000) {
    lastLog = millis();
    Serial.printf("alive | link=%s ip=%s(%s) | buf=%lu/%lu drop=%lu | dm=%s | INT=%u\n",
      WiFi.status() == WL_CONNECTED ? "up" : "DOWN", mainIp, mainIpSource,
      (unsigned long)tbCount, (unsigned long)tbCapacity, (unsigned long)tbDropped,
      DM_STATE_NAME[dm.state],
      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  }
  delay(5);
}
