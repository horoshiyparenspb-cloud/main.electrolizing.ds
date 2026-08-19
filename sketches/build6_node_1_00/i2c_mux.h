// [build6.00] Electrolyzer Na2SO4 — Build 6 / измерительный узел
// ============================================================================
// i2c_mux.h — МУЛЬТИПЛЕКСОР I2C TCA9548A + КАРТА ИЗМЕРИТЕЛЬНЫХ КАНАЛОВ
// ----------------------------------------------------------------------------
// ЗАЧЕМ. Инвентаризация дала 13 аналоговых каналов:
//     pH 4 + ИСЭ Na+ 4 + ОВП 2 + EC 2 + вес 1
// Дифференциальное включение обязательно (без него щелочной католит, то есть
// целевой продукт NaOH, читается нулём) и даёт 2 канала на микросхему.
// Значит нужно 7 x ADS1115.
//
// У ADS1115 всего ЧЕТЫРЕ адреса: 0x48, 0x49, 0x4A, 0x4B. На одной шине
// помещается 4 чипа = 8 каналов. Нужно 13. Это не предпочтение, а физическая
// нехватка адресного пространства.
//
// TCA9548A разделяет шину на 8 независимых сегментов, в каждом свои 4 адреса.
// Итого до 32 микросхем. Стоимость ~200 руб против ~600 руб за лишний
// контроллер с корпусом, питанием и третьей прошивкой.
//
// *** ПРИНЦИП РАСКЛАДКИ: СЕГМЕНТ = ТОЧКА ОТБОРА ПРОБЫ ***
// Не «сегмент 0 — все pH, сегмент 1 — все ИСЭ», а «сегмент 0 — вход анолита
// целиком». Причина метрологическая, а не эстетическая:
//   1) Электроды одной точки опрашиваются подряд, в пределах ~10 мс.
//      Для поправки на щелочную ошибку по Никольскому-Эйзенману нужны
//      ОДНОВРЕМЕННЫЕ pH и [Na+]; разнеся их, мы считали бы поправку по
//      несвязанным во времени данным.
//   2) Общая земля сегмента. Разность потенциалов земель входит в результат
//      напрямую, а сигналы здесь милливольтовые.
//   3) Отказ сегмента = потеря одной точки целиком, а не половины данных
//      по каждой точке. Диагностика однозначна.
//
// ОТКАЗОУСТОЙЧИВОСТЬ. Мультиплексор — единая точка отказа для ВСЕХ датчиков.
// Поэтому: (а) присутствие проверяется при старте и периодически;
// (б) при отказе канал отдаёт NAN, а не последнее значение — иначе оператор
// увидит «замороженные» показания и примет их за настоящие.
// ============================================================================
#pragma once

#define I2C_MUX_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <math.h>

// Адрес TCA9548A: 0x70..0x77 (задаётся перемычками A0..A2)
#define MUX_ADDR_DEFAULT 0x70
#define MUX_SEG_COUNT    8
#define MUX_SEG_NONE     0xFF

// ---------------------------------------------------------------------------
// Карта каналов. Единственное место, где описано «что где подключено».
// Менять монтаж -> менять только эту таблицу.
// ---------------------------------------------------------------------------
enum ChanKind : uint8_t { CH_PH = 0, CH_ISE, CH_ORP, CH_EC, CH_WEIGHT, CH_KIND_COUNT };

static const char* CHAN_KIND_NAME[CH_KIND_COUNT] = { "ph", "ise", "orp", "ec", "weight" };

struct ChanMap {
  const char* key;      // имя поля в телеметрии
  uint8_t seg;          // сегмент мультиплексора = точка отбора
  uint8_t addr;         // адрес ADS1115 внутри сегмента
  uint8_t pair;         // 0 = AIN0-AIN1, 1 = AIN2-AIN3 (дифференциально)
  uint8_t kind;         // ChanKind — определяет модель калибровки
};

// Сегмент = точка отбора. Внутри сегмента все электроды этой точки.
#define SEG_ANODE_IN    0
#define SEG_ANODE_OUT   1
#define SEG_CATH_IN     2
#define SEG_CATH_OUT    3
#define SEG_GRAVIMETRY  4
// сегменты 5..7 — резерв под расширение (ещё 12 чипов = 24 канала)

static const ChanMap CHAN_MAP[] = {
  // вход анолита
  { "ph_anode_in",    SEG_ANODE_IN,   0x48, 0, CH_PH  },
  { "ise_anode_in",   SEG_ANODE_IN,   0x48, 1, CH_ISE },
  // выход анолита — здесь же ОВП и EC, это рабочая точка процесса
  { "ph_anode_out",   SEG_ANODE_OUT,  0x48, 0, CH_PH  },
  { "ise_anode_out",  SEG_ANODE_OUT,  0x48, 1, CH_ISE },
  { "orp_anode",      SEG_ANODE_OUT,  0x49, 0, CH_ORP },
  { "ec_anode",       SEG_ANODE_OUT,  0x49, 1, CH_EC  },
  // вход католита
  { "ph_cath_in",     SEG_CATH_IN,    0x48, 0, CH_PH  },
  { "ise_cath_in",    SEG_CATH_IN,    0x48, 1, CH_ISE },
  // выход католита — целевой продукт NaOH
  { "ph_cath_out",    SEG_CATH_OUT,   0x48, 0, CH_PH  },
  { "ise_cath_out",   SEG_CATH_OUT,   0x48, 1, CH_ISE },
  { "orp_cath",       SEG_CATH_OUT,   0x49, 0, CH_ORP },
  { "ec_cath",        SEG_CATH_OUT,   0x49, 1, CH_EC  },
  // гравиметрия — метрологически самый надёжный канал установки
  { "weight",         SEG_GRAVIMETRY, 0x48, 0, CH_WEIGHT },
};
static const uint8_t CHAN_COUNT = sizeof(CHAN_MAP) / sizeof(CHAN_MAP[0]);

// --- состояние ---
static uint8_t  muxAddr        = MUX_ADDR_DEFAULT;
static bool     muxPresent     = false;
static uint8_t  muxCurrentSeg  = MUX_SEG_NONE;
static uint32_t muxSwitchCount = 0;
static uint32_t muxErrorCount  = 0;
// Присутствие ADS1115 по каналам карты: заполняется при сканировании.
static bool     chanPresent[sizeof(CHAN_MAP) / sizeof(CHAN_MAP[0])] = { false };
static float    chanVolts[sizeof(CHAN_MAP) / sizeof(CHAN_MAP[0])];

/** Байт выбора сегмента. Один бит на сегмент; 0 = все выключены. */
static uint8_t muxSegMask(uint8_t seg) {
  if (seg >= MUX_SEG_COUNT) return 0;
  return (uint8_t)(1u << seg);
}

/** Проверка корректности карты каналов: дубликаты адресуют один вход дважды.
 *  Вызывается тестом и при старте — ошибка монтажной таблицы иначе
 *  проявилась бы как «два датчика показывают одно и то же». */
static bool chanMapValid(uint8_t* dupIndex) {
  for (uint8_t i = 0; i < CHAN_COUNT; i++)
    for (uint8_t j = (uint8_t)(i + 1); j < CHAN_COUNT; j++)
      if (CHAN_MAP[i].seg  == CHAN_MAP[j].seg &&
          CHAN_MAP[i].addr == CHAN_MAP[j].addr &&
          CHAN_MAP[i].pair == CHAN_MAP[j].pair) {
        if (dupIndex) *dupIndex = j;
        return false;
      }
  return true;
}

/** Сколько сегментов реально задействовано (для отчёта о занятости). */
static uint8_t chanSegmentsUsed() {
  bool used[MUX_SEG_COUNT] = { false };
  for (uint8_t i = 0; i < CHAN_COUNT; i++)
    if (CHAN_MAP[i].seg < MUX_SEG_COUNT) used[CHAN_MAP[i].seg] = true;
  uint8_t n = 0;
  for (uint8_t s = 0; s < MUX_SEG_COUNT; s++) if (used[s]) n++;
  return n;
}

// ---------------------------------------------------------------------------
// ПОЭТАПНОЕ ОСНАЩЕНИЕ (требование заказчика: датчики докупаются постепенно).
//
// Наивная реализация ломается так:
//   датчика нет            -> канал шлёт 0.0        -> оператор видит pH=0 и верит
//   датчик добавили        -> нужна перепрошивка    -> стенд простаивает
//   датчик снят на поверку -> поле исчезло из JSON  -> фронтенд рисует разрыв
//
// Поэтому: состав оборудования определяется СКАНИРОВАНИЕМ при старте, а не
// константой в коде. Добавили модуль -> перезагрузили -> канал появился сам.
// Отсутствующий канал отдаёт NAN и остаётся в кадре с признаком "не смонтирован":
// «нет данных» и «ноль» — принципиально разные вещи.
// ---------------------------------------------------------------------------

/** Битовая маска смонтированных каналов — уходит в телеметрию.
 *  Главный по ней знает, какие величины существуют СЕЙЧАС, и не считает
 *  отсутствие датчика неисправностью. */
static uint16_t chanMountedMask() {
  uint16_t m = 0;
  for (uint8_t i = 0; i < CHAN_COUNT && i < 16; i++)
    if (chanPresent[i]) m |= (uint16_t)(1u << i);
  return m;
}

/** Изменился ли состав оборудования с прошлого запуска.
 *  Факт установки или снятия датчика — событие для фискального журнала:
 *  без него в архиве нельзя объяснить, почему величина вдруг появилась. */
static bool chanMaskChanged(uint16_t prevMask, uint16_t nowMask,
                            uint16_t* added, uint16_t* removed) {
  if (added)   *added   = (uint16_t)(nowMask & ~prevMask);
  if (removed) *removed = (uint16_t)(prevMask & ~nowMask);
  return prevMask != nowMask;
}

/** Минимальный состав для пуска опыта.
 *  Требование метрологии: без pH и температуры выхода католита расчёт выхода
 *  по току недостоверен — целевой продукт не контролируется. Остальные
 *  каналы желательны, но не блокируют работу на этапе оснащения. */
static bool chanMinimalSetOk(uint16_t mask, const char** why) {
  struct { const char* key; const char* reason; } req[] = {
    { "ph_cath_out", "нет pH выхода католита — целевой продукт NaOH не контролируется" },
  };
  for (auto& r : req) {
    uint8_t i = 0;
    for (; i < CHAN_COUNT; i++) if (strcmp(CHAN_MAP[i].key, r.key) == 0) break;
    if (i >= CHAN_COUNT || i >= 16 || !(mask & (1u << i))) {
      if (why) *why = r.reason;
      return false;
    }
  }
  if (why) *why = "";
  return true;
}

/** Индекс канала по имени; CHAN_COUNT если не найден. */
static uint8_t chanIndexOf(const char* key) {
  for (uint8_t i = 0; i < CHAN_COUNT; i++)
    if (strcmp(CHAN_MAP[i].key, key) == 0) return i;
  return CHAN_COUNT;
}

/**
 * Оценка времени полного цикла опроса, мс.
 * Нужна, чтобы убедиться: 13 каналов укладываются в период телеметрии.
 * Расчёт: время преобразования ADS1115 + переключение сегмента + чтение.
 */
static uint32_t chanCycleTimeMs(uint16_t sps, uint8_t samplesAvg) {
  if (sps == 0) sps = 128;
  if (samplesAvg == 0) samplesAvg = 1;
  float conv = 1000.0f / (float)sps;        // преобразование
  float perCh = (conv + 0.5f) * samplesAvg  // + чтение регистра
              + 0.15f;                       // + переключение сегмента
  return (uint32_t)(perCh * CHAN_COUNT + 0.5f);
}

#ifdef ARDUINO
#include <Wire.h>

/** Переключение на сегмент. Возвращает false при ошибке шины. */
static bool muxSelect(uint8_t seg) {
  if (!muxPresent) return false;
  if (seg == muxCurrentSeg) return true;      // лишних транзакций не делаем
  Wire.beginTransmission(muxAddr);
  Wire.write(muxSegMask(seg));
  if (Wire.endTransmission() != 0) {
    muxErrorCount++;
    muxCurrentSeg = MUX_SEG_NONE;
    return false;
  }
  muxCurrentSeg = seg;
  muxSwitchCount++;
  return true;
}

/** Отключить все сегменты — изоляция шины между циклами опроса. */
static void muxDeselectAll() {
  if (!muxPresent) return;
  Wire.beginTransmission(muxAddr);
  Wire.write((uint8_t)0);
  Wire.endTransmission();
  muxCurrentSeg = MUX_SEG_NONE;
}

/** Поиск мультиплексора по всем возможным адресам 0x70..0x77. */
static bool muxProbe() {
  for (uint8_t a = 0x70; a <= 0x77; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) {
      muxAddr = a; muxPresent = true;
      Serial.printf("[MUX] TCA9548A найден @0x%02X\n", a);
      return true;
    }
  }
  muxPresent = false;
  // Отсутствие мультиплексора — не молчаливая деградация: без него доступны
  // максимум 8 каналов из 13, и оператор должен знать об этом сразу.
  Serial.println("[MUX] TCA9548A НЕ НАЙДЕН: доступно не более 8 каналов из 13");
  return false;
}

/** Есть ли устройство по адресу в текущем сегменте. */
static bool i2cPresentHere(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

/** Сканирование карты: какие ADS1115 реально смонтированы. */
static uint8_t chanScan() {
  uint8_t found = 0;
  for (uint8_t i = 0; i < CHAN_COUNT; i++) {
    chanVolts[i] = NAN;
    if (!muxSelect(CHAN_MAP[i].seg)) { chanPresent[i] = false; continue; }
    chanPresent[i] = i2cPresentHere(CHAN_MAP[i].addr);
    if (chanPresent[i]) found++;
  }
  muxDeselectAll();
  Serial.printf("[MUX] каналов смонтировано: %u из %u (сегментов %u из %u)\n",
                found, CHAN_COUNT, chanSegmentsUsed(), MUX_SEG_COUNT);
  for (uint8_t i = 0; i < CHAN_COUNT; i++)
    if (!chanPresent[i])
      Serial.printf("[MUX]   нет: %-14s (сегм %u, 0x%02X, пара %u)\n",
                    CHAN_MAP[i].key, CHAN_MAP[i].seg,
                    CHAN_MAP[i].addr, CHAN_MAP[i].pair);
  return found;
}

/** Сводка для телеметрии и диагностики. */
static String muxStatusJson() {
  char b[192];
  uint8_t present = 0;
  for (uint8_t i = 0; i < CHAN_COUNT; i++) if (chanPresent[i]) present++;
  snprintf(b, sizeof(b),
    "{\"present\":%s,\"addr\":\"0x%02X\",\"channels\":%u,\"mounted\":%u,"
    "\"segments_used\":%u,\"switches\":%lu,\"errors\":%lu}",
    muxPresent ? "true" : "false", muxAddr, CHAN_COUNT, present,
    chanSegmentsUsed(), (unsigned long)muxSwitchCount, (unsigned long)muxErrorCount);
  return String(b);
}
#endif // ARDUINO
