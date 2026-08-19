// [build6.00] Electrolyzer Na2SO4 — Build 6 / объединённый узел (вариант B)
// ============================================================================
// telemetry_buffer.h — БУФЕР ТЕЛЕМЕТРИИ В PSRAM + ЗАЩИТА ОТ ПОТЕРИ ДАННЫХ
// ----------------------------------------------------------------------------
// КОНТЕКСТ. Принят вариант B: измерения и управление БП совмещены на одной
// плате SparkleION XH-S3E (8 МБ PSRAM). Совмещение снимает одно устройство,
// но создаёт риск: отказ подсистемы USB/PSU может затронуть измерения.
//
// *** БУФЕРИЗАЦИЯ РЕШАЕТ ТОЛЬКО ПОЛОВИНУ ЗАДАЧИ. ЭТО ВАЖНО ПОНИМАТЬ. ***
//   Буфер лечит:     потерю кадров при обрыве Wi-Fi, перезагрузку главного,
//                    кратковременную занятость сети.
//   Буфер НЕ лечит:  зависание самого цикла измерений из-за блокирующего
//                    USB-вызова — в буфер тогда просто нечего класть.
// Поэтому вторая половина решения — РАЗДЕЛЕНИЕ ЗАДАЧ ПО ЯДРАМ (см. ниже
// tbTaskLayout): измерения на ядре 0, USB/PSU на ядре 1, обмен через очередь.
// Зависший USB-стек не останавливает опрос датчиков.
//
// ПОЧЕМУ ФОРМАТ БИНАРНЫЙ, А НЕ JSON
//   Запись телеметрии в JSON занимает ~700 Б, в бинарном виде — 100 Б.
//   При 1 Гц и буфере 2 МБ это разница между 0.8 ч и 5.8 ч автономии.
//   JSON собирается только в момент отправки, из бинарной записи.
//
// ПОЧЕМУ КОЛЬЦО, А НЕ ОЧЕРЕДЬ С ОТКАЗОМ
//   Когда буфер полон, теряться должны СТАРЫЕ данные, а не новые: свежие
//   показания важнее, а факт переполнения фиксируется счётчиком dropped —
//   тихой потери нет, она видна в диагностике.
// ============================================================================
#pragma once

#define TELEMETRY_BUFFER_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <math.h>

// Число аналоговых каналов совпадает с картой i2c_mux.h.
// Задано числом, а не include: буфер не должен зависеть от драйвера шины.
#define TB_CHAN_MAX   16
#define TB_TEMP_MAX   4

// Флаги качества записи. Хранятся в самой записи: без них при разборе
// архива нельзя отличить «датчика не было» от «датчик врал».
#define TB_FLAG_PSU_OK      0x0001u
#define TB_FLAG_MUX_OK      0x0002u
#define TB_FLAG_EXP_RUN     0x0004u
#define TB_FLAG_PARTIAL     0x0008u   // часть каналов отсутствовала
#define TB_FLAG_BACKFILL    0x0010u   // запись досылается из буфера

#pragma pack(push, 1)
struct TelemetryRec {
  uint32_t ts;                    // millis() узла на момент измерения
  float    chan[TB_CHAN_MAX];     // аналоговые каналы, NAN = нет данных
  float    temp[TB_TEMP_MAX];     // температуры по точкам
  float    flowA, flowC;          // расход, мл/мин
  float    psuV, psuI, psuP;      // блок питания
  uint16_t flags;                 // TB_FLAG_*
  uint16_t chanMask;              // какие каналы БЫЛИ смонтированы
  uint32_t crc;                   // CRC32 всех полей выше
};
#pragma pack(pop)

// --- состояние кольца ---
static TelemetryRec* tbRing     = nullptr;
static uint32_t      tbCapacity = 0;      // записей
static uint32_t      tbHead     = 0;      // куда пишем
static uint32_t      tbCount    = 0;      // сколько неотправленных
static uint32_t      tbTail     = 0;      // откуда досылаем
static uint32_t      tbDropped  = 0;      // потеряно из-за переполнения
static uint32_t      tbSent     = 0;
static bool          tbInPsram  = false;

/** CRC32 (тот же полином, что в фискальном журнале — единая проверка). */
static uint32_t tbCrc32(const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= p[i];
    for (uint8_t b = 0; b < 8; b++)
      crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
  }
  return ~crc;
}

static uint32_t tbRecCrc(const TelemetryRec& r) {
  return tbCrc32(&r, sizeof(TelemetryRec) - sizeof(uint32_t));
}
static bool tbRecIntact(const TelemetryRec& r) { return r.crc == tbRecCrc(r); }

/** Инициализация записи: ВСЕ каналы в NAN.
 *  Ноль недопустим: pH=0 — правдоподобное значение, оператор ему поверит.
 *  «Нет данных» и «ноль» обязаны различаться. */
static void tbRecInit(TelemetryRec& r, uint32_t ts) {
  memset(&r, 0, sizeof(r));
  r.ts = ts;
  for (uint8_t i = 0; i < TB_CHAN_MAX; i++) r.chan[i] = NAN;
  for (uint8_t i = 0; i < TB_TEMP_MAX; i++) r.temp[i] = NAN;
  r.flowA = r.flowC = NAN;
  r.psuV = r.psuI = r.psuP = NAN;
}

/** Сколько записей поместится в заданный объём. */
static uint32_t tbCapacityFor(uint32_t bytes) {
  return bytes / (uint32_t)sizeof(TelemetryRec);
}
/** На сколько часов хватит буфера при заданном периоде, мс. */
static float tbHoursFor(uint32_t capacity, uint32_t periodMs) {
  if (!periodMs) return 0;
  return (float)capacity * periodMs / 3600000.0f;
}

/** Запись в кольцо. При переполнении вытесняется САМАЯ СТАРАЯ. */
static bool tbPush(const TelemetryRec& src) {
  if (!tbRing || !tbCapacity) return false;
  TelemetryRec r = src;
  r.crc = tbRecCrc(r);
  tbRing[tbHead] = r;
  tbHead = (tbHead + 1) % tbCapacity;
  if (tbCount < tbCapacity) {
    tbCount++;
  } else {
    // Буфер полон: свежие данные важнее старых, но факт фиксируем.
    tbDropped++;
    tbTail = (tbTail + 1) % tbCapacity;
  }
  return true;
}

/** Взять самую старую неотправленную запись, не удаляя. */
static bool tbPeek(TelemetryRec& out) {
  if (!tbRing || tbCount == 0) return false;
  out = tbRing[tbTail];
  // Повреждённую запись пропускаем, но не молча — вернём false после сдвига.
  if (!tbRecIntact(out)) {
    tbTail = (tbTail + 1) % tbCapacity;
    tbCount--;
    return false;
  }
  return true;
}

/** Подтвердить отправку самой старой записи. */
static void tbAck() {
  if (!tbRing || tbCount == 0) return;
  tbTail = (tbTail + 1) % tbCapacity;
  tbCount--;
  tbSent++;
}

/** Заполненность, %. Для диагностики: рост говорит о проблемах связи. */
static uint8_t tbFillPercent() {
  if (!tbCapacity) return 0;
  return (uint8_t)((uint64_t)tbCount * 100 / tbCapacity);
}

// ---------------------------------------------------------------------------
// РАСКЛАДКА ЗАДАЧ ПО ЯДРАМ — вторая половина защиты (см. шапку).
// Описана данными, а не комментарием, чтобы проверяться тестом.
// ---------------------------------------------------------------------------
struct TaskSlot {
  const char* name;
  uint8_t core;        // 0 или 1
  uint16_t stack;      // слов
  uint8_t priority;
  bool     blocking;   // задача может блокироваться надолго
};

static const TaskSlot TASK_LAYOUT[] = {
  // Ядро 0 — измерения. Ни одна задача здесь не должна блокироваться надолго.
  { "meas",      0, 4096, 3, false },   // опрос ADS1115 через мультиплексор
  { "telemetry", 0, 4096, 2, false },   // сборка записей и запись в кольцо
  // Ядро 1 — всё, что может зависнуть: USB-стек и сеть.
  { "psu_usb",   1, 4096, 2, true  },   // USB Host + SCPI: БЛОКИРУЮЩАЯ
  { "net_tx",    1, 4096, 1, true  },   // отправка телеметрии: БЛОКИРУЮЩАЯ
};
static const uint8_t TASK_COUNT = sizeof(TASK_LAYOUT) / sizeof(TASK_LAYOUT[0]);

/** Проверка раскладки: измерения не должны делить ядро с блокирующими.
 *  Ради этого правила и затевалось разделение — тест не даст его нарушить. */
static bool taskLayoutValid(const char** why) {
  for (uint8_t i = 0; i < TASK_COUNT; i++) {
    if (TASK_LAYOUT[i].blocking) continue;
    for (uint8_t j = 0; j < TASK_COUNT; j++) {
      if (!TASK_LAYOUT[j].blocking) continue;
      if (TASK_LAYOUT[i].core == TASK_LAYOUT[j].core) {
        if (why) *why = "измерительная задача делит ядро с блокирующей";
        return false;
      }
    }
  }
  return true;
}

#ifdef ARDUINO
#include <esp_heap_caps.h>

/** Выделение кольца в PSRAM. Только PSRAM: держать мегабайты в SRAM нельзя,
 *  а тихо переехать в SRAM при отсутствии PSRAM — та самая скрытая
 *  деградация, из-за которой в Build 5 отказывала сеть. Лучше явный отказ. */
static bool tbInit(uint32_t bytes) {
  uint32_t cap = tbCapacityFor(bytes);
  if (!cap) return false;
  tbRing = (TelemetryRec*)heap_caps_malloc(cap * sizeof(TelemetryRec), MALLOC_CAP_SPIRAM);
  if (!tbRing) {
    tbCapacity = 0; tbInPsram = false;
    Serial.printf("[TB] ОШИБКА: не выделено %u КБ в PSRAM. Буфера НЕТ.\n",
                  (unsigned)(bytes / 1024));
    Serial.println("[TB] Проверьте: Tools -> PSRAM должен быть включён.");
    return false;
  }
  tbCapacity = cap; tbHead = tbTail = tbCount = 0; tbInPsram = true;
  Serial.printf("[TB] буфер %u КБ в PSRAM: %u записей, %.1f ч при 1 Гц\n",
                (unsigned)(bytes / 1024), (unsigned)cap, tbHoursFor(cap, 1000));
  return true;
}

static String tbStatusJson() {
  char b[192];
  snprintf(b, sizeof(b),
    "{\"psram\":%s,\"capacity\":%lu,\"pending\":%lu,\"fill_pct\":%u,"
    "\"dropped\":%lu,\"sent\":%lu,\"rec_bytes\":%u}",
    tbInPsram ? "true" : "false", (unsigned long)tbCapacity,
    (unsigned long)tbCount, tbFillPercent(),
    (unsigned long)tbDropped, (unsigned long)tbSent,
    (unsigned)sizeof(TelemetryRec));
  return String(b);
}
#endif // ARDUINO
