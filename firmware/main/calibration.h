// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// calibration.h — ДВИЖОК КАЛИБРОВКИ ИЗМЕРИТЕЛЬНЫХ КАНАЛОВ
// ----------------------------------------------------------------------------
// Перенесён из Build 5 ПОСЛЕ РЕВИЗИИ. Что изменено и почему:
//
// 1) КАНАЛЫ АДРЕСУЮТСЯ ПО ИМЕНИ, А НЕ ПО ИНДЕКСУ enum.
//    В Build 5 было `enum CalCh { CAL_PH_A=0, ... CAL_CH_COUNT }`, и индекс
//    служил ключом в NVS. При 8 фиксированных каналах это работало. В Build 6
//    каналов 13, состав меняется по мере оснащения (требование E-01..E-06),
//    и вставка нового канала в середину enum СДВИНУЛА БЫ все последующие
//    индексы: калибровка pH молча применилась бы к ОВП. Ключ — строка.
//
// 2) ИСПРАВЛЕНА ТЕМПЕРАТУРНАЯ КОМПЕНСАЦИЯ pH.
//    Build 5 вращал характеристику вокруг V = 0:
//        slope(T) = slope_cal / (T_abs / Tcal_abs)
//    Но у реального электрода есть потенциал асимметрии: при pH 7 он даёт
//    не 0 мВ, а 20-50 мВ. Вращать нужно вокруг ИЗОПОТЕНЦИАЛЬНОЙ ТОЧКИ.
//    Расчёт ошибки старой формулы (буферы 4.01/6.86 при 25 °C, проба pH 13
//    при 60 °C):
//        смещение  0 мВ -> ошибка 0.000 pH
//        смещение 20 мВ -> ошибка +0.036 pH
//        смещение 50 мВ -> ошибка +0.089 pH   <- изношенный электрод
//    0.089 pH сопоставимо со всем бюджетом неопределённости канала.
//
// 3) МОДЕЛЬ КАНАЛА ЗАДАЁТСЯ ЯВНО, А НЕ ВЫВОДИТСЯ ИЗ ИНДЕКСА.
//    Было `bool bipolarSensor = (ch <= CAL_NA_C);` — при добавлении канала
//    это условие тихо перестало бы работать.
//
// ЧТО СОХРАНЕНО БЕЗ ИЗМЕНЕНИЙ (проверено в Build 5, менять нет причин):
//    * CRC32 записи калибровки — обнаружение порчи в NVS;
//    * защита от клиппинга ПО МОДУЛЮ напряжения, а не по знаку: после
//      перехода на дифференциальное включение отрицательные значения стали
//      легитимными, и отбрасывать их нельзя;
//    * NAN вместо фиктивного значения для неоткалиброванного канала;
//    * прослеживаемость: оператор, стандартный образец, срок годности.
// ============================================================================
#pragma once

#define CALIBRATION_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <math.h>

// Максимум каналов калибровки. Совпадает с картой i2c_mux.h, но задан числом:
// движок калибровки не должен зависеть от драйвера шины узла.
#define CAL_MAX_CH 16

// Модель преобразования «вольты -> физическая величина».
enum CalModel : uint8_t {
  CAL_LINEAR = 0,   // y = V*slope + offset            (pH, ОВП, EC, вес)
  CAL_NERNST = 1,   // c = ref * 10^((V - E0)/S)       (ИСЭ)
};

// Тип датчика. Задаётся ЯВНО при регистрации канала, а не выводится из
// индекса: в Build 5 условие `ch <= CAL_NA_C` сломалось бы при добавлении
// канала в середину списка.
enum SensorKind : uint8_t {
  SK_PH = 0,      // биполярный, температурная компенсация вокруг pH_iso
  SK_ORP,         // биполярный, без компенсации
  SK_ISE,         // биполярный, Нернст
  SK_EC,          // униполярный, приведение к 25 °C
  SK_WEIGHT,      // униполярный, линейный
  SK_GENERIC,     // прочее
};

/** Может ли датчик давать отрицательное напряжение.
 *  От этого зависит трактовка «ровно ноль» как клиппинга. */
static bool skIsBipolar(uint8_t kind) {
  return kind == SK_PH || kind == SK_ORP || kind == SK_ISE;
}

// Порог детекта клиппинга: |V| <= порога означает «прижато к нулю».
// ВАЖНО: проверяется МОДУЛЬ, а не знак — отрицательные значения легитимны
// при дифференциальном включении.
static const float CAL_CLIP_FLOOR_V = 0.0005f;   // 0.5 мВ

#pragma pack(push, 1)
struct ChannelCal {
  char     key[16];        // имя канала: устойчивый идентификатор вместо индекса
  uint8_t  model;          // CalModel
  uint8_t  kind;           // SensorKind
  uint8_t  valid;          // 1 = откалиброван
  uint8_t  tempComp;       // 1 = применять температурную компенсацию
  float    slope;          // LINEAR: ед/В | NERNST: В/декаду
  float    offset;         // LINEAR: ед   | NERNST: E0, В
  float    tCalC;          // температура калибровки, °C
  float    refValue;       // NERNST: опорная концентрация при E0
  float    isoV;           // pH: напряжение изопотенциальной точки, В
  float    isoY;           // pH: величина в изопотенциальной точке (обычно 7)
  uint32_t tsUnix;         // время калибровки; 0 = неизвестно
  uint32_t intervalDays;   // межкалибровочный интервал
  char     operatorName[16];
  char     standardId[24];
  uint32_t crc;
};
#pragma pack(pop)

static ChannelCal calTable[CAL_MAX_CH];
static uint8_t    calCount = 0;

struct CalStats {
  uint32_t clipCount[CAL_MAX_CH];
  uint32_t tamperCount;
};
static CalStats calStats;

// --------------------------- CRC32 (IEEE 802.3) ----------------------------
static uint32_t calCrc32(const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= p[i];
    for (uint8_t b = 0; b < 8; b++)
      crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
  }
  return ~crc;
}
static uint32_t calRecordCrc(const ChannelCal& c) {
  return calCrc32(&c, sizeof(ChannelCal) - sizeof(uint32_t));
}
static bool calRecordIntact(const ChannelCal& c) { return c.crc == calRecordCrc(c); }

/** Индекс канала по имени; CAL_MAX_CH если не найден. */
static uint8_t calIndexOf(const char* key) {
  if (!key) return CAL_MAX_CH;
  for (uint8_t i = 0; i < calCount; i++)
    if (strncmp(calTable[i].key, key, sizeof(calTable[i].key)) == 0) return i;
  return CAL_MAX_CH;
}

/**
 * Регистрация канала. Вызывается при обнаружении датчика — состав
 * определяется сканированием, а не задан константой (E-01).
 * Повторная регистрация того же ключа НЕ создаёт дубликат и НЕ стирает
 * существующую калибровку: датчик мог быть снят на поверку и возвращён.
 */
static uint8_t calRegister(const char* key, uint8_t kind, uint8_t model) {
  uint8_t i = calIndexOf(key);
  if (i < CAL_MAX_CH) return i;                 // уже есть — сохраняем настройки
  if (calCount >= CAL_MAX_CH) return CAL_MAX_CH;
  ChannelCal& c = calTable[calCount];
  memset(&c, 0, sizeof(c));
  snprintf(c.key, sizeof(c.key), "%s", key);
  c.kind = kind; c.model = model;
  c.refValue = 1.0f;
  c.tCalC = 25.0f;
  c.isoY = 7.0f;                                // изопотенциальная точка pH
  c.tempComp = (kind == SK_PH || kind == SK_ISE || kind == SK_EC) ? 1 : 0;
  c.crc = calRecordCrc(c);
  return calCount++;
}

/** Единица измерения канала — для UI и отчётов. */
static const char* calUnit(uint8_t kind) {
  switch (kind) {
    case SK_PH:     return "pH";
    case SK_ORP:    return "mV";
    case SK_ISE:    return "M";
    case SK_EC:     return "mS/cm";
    case SK_WEIGHT: return "g";
    default:        return "";
  }
}

// ---------------------------------------------------------------------------
// ПРИМЕНЕНИЕ КАЛИБРОВКИ
//   volts — сырое напряжение от узла
//   tempC — температура среды (NAN -> компенсация по температуре калибровки)
//   Возврат: физическая величина или NAN, если применить нельзя.
// ---------------------------------------------------------------------------
static float calApplyIdx(uint8_t idx, float volts, float tempC) {
  if (idx >= calCount) return NAN;
  ChannelCal& c = calTable[idx];
  if (!c.valid) return NAN;                     // не откалиброван — честный n/a
  if (!isfinite(volts)) return NAN;

  // Клиппинг: ровно ноль у биполярного датчика означает «прижато»,
  // а не «нулевой потенциал». Проверяется МОДУЛЬ (см. шапку).
  if (skIsBipolar(c.kind) && fabsf(volts) <= CAL_CLIP_FLOOR_V) {
    if (idx < CAL_MAX_CH) calStats.clipCount[idx]++;
    return NAN;
  }

  float T = isfinite(tempC) ? tempC : c.tCalC;

  if (c.model == CAL_NERNST) {
    float S = c.slope;
    if (c.tempComp) S *= (273.15f + T) / (273.15f + c.tCalC);
    if (fabsf(S) < 1e-9f) return NAN;
    float ex = (volts - c.offset) / S;
    if (ex < -30.0f || ex > 30.0f) return NAN;  // защита от переполнения
    return c.refValue * powf(10.0f, ex);
  }

  // --- LINEAR ---
  float slope = c.slope;

  if (c.kind == SK_PH && c.tempComp) {
    // ИСПРАВЛЕНО ПРОТИВ BUILD 5: вращение вокруг ИЗОПОТЕНЦИАЛЬНОЙ ТОЧКИ.
    // Наклон электрода пропорционален абсолютной температуре (Нернст),
    // но характеристика поворачивается вокруг точки (isoV, isoY), а не
    // вокруг V = 0. При смещении 50 мВ старая формула давала +0.089 pH.
    float k = (273.15f + T) / (273.15f + c.tCalC);
    if (k > 1e-6f) slope = c.slope / k;
    return c.isoY + (volts - c.isoV) * slope;
  }

  float phys = volts * slope + c.offset;

  if (c.kind == SK_EC && c.tempComp && isfinite(tempC)) {
    // Приведение проводимости к 25 °C: EC25 = EC / (1 + 0.02*(T-25))
    float k = 1.0f + 0.02f * (T - 25.0f);
    if (k > 1e-6f) phys /= k;
  }
  return phys;
}

/** Применение по имени канала — основной путь. */
static float calApply(const char* key, float volts, float tempC) {
  return calApplyIdx(calIndexOf(key), volts, tempC);
}

// ---------------------------------------------------------------------------
// КАЛИБРОВКА ПО ДВУМ ТОЧКАМ
//   LINEAR: slope=(y2-y1)/(v2-v1), offset=y1-slope*v1
//   pH:     дополнительно вычисляется изопотенциальная точка
//   NERNST: S=(v2-v1)/(lg y2 - lg y1), E0=v1-S*lg(y1/ref)
// ---------------------------------------------------------------------------
static bool calTwoPointIdx(uint8_t idx, float v1, float y1, float v2, float y2, float tCalC) {
  if (idx >= calCount) return false;
  ChannelCal& c = calTable[idx];
  if (!isfinite(v1) || !isfinite(v2) || !isfinite(y1) || !isfinite(y2)) return false;
  if (fabsf(v2 - v1) < 1e-6f) return false;     // точки неразличимы

  if (c.model == CAL_NERNST) {
    if (y1 <= 0 || y2 <= 0) return false;
    float d = log10f(y2) - log10f(y1);
    if (fabsf(d) < 1e-9f) return false;
    c.slope  = (v2 - v1) / d;
    c.offset = v1 - c.slope * log10f(y1 / (c.refValue > 0 ? c.refValue : 1.0f));
  } else {
    c.slope  = (y2 - y1) / (v2 - v1);
    c.offset = y1 - c.slope * v1;
    if (c.kind == SK_PH) {
      // Изопотенциальная точка: напряжение, при котором показание = isoY.
      // Без неё температурная компенсация вращала бы характеристику
      // вокруг нуля — источник ошибки до 0.089 pH.
      if (fabsf(c.slope) < 1e-9f) return false;
      c.isoV = (c.isoY - c.offset) / c.slope;
    }
  }
  c.tCalC = isfinite(tCalC) ? tCalC : 25.0f;
  c.valid = 1;
  c.crc   = calRecordCrc(c);
  return true;
}

static bool calTwoPoint(const char* key, float v1, float y1, float v2, float y2, float tCalC) {
  return calTwoPointIdx(calIndexOf(key), v1, y1, v2, y2, tCalC);
}

/** Достоверность калибровки pH: наклон 90..105 % от теоретического.
 *  Электрод с наклоном < 90 % подлежит замене. */
static float calPhSlopePct(uint8_t idx) {
  if (idx >= calCount) return NAN;
  ChannelCal& c = calTable[idx];
  if (c.kind != SK_PH || !c.valid || fabsf(c.slope) < 1e-9f) return NAN;
  float mvPerPh = 1000.0f / fabsf(c.slope);
  float theor   = 0.19841f * (273.15f + c.tCalC);   // мВ/pH по Нернсту
  return mvPerPh / theor * 100.0f;
}

/** Истёк ли межкалибровочный интервал. */
static bool calExpired(uint8_t idx, uint32_t nowUnix) {
  if (idx >= calCount) return false;
  ChannelCal& c = calTable[idx];
  if (!c.valid || !c.intervalDays || !c.tsUnix || !nowUnix) return false;
  return (nowUnix - c.tsUnix) > c.intervalDays * 86400UL;
}
static bool calAnyExpired(uint32_t nowUnix) {
  for (uint8_t i = 0; i < calCount; i++) if (calExpired(i, nowUnix)) return true;
  return false;
}

/** Сколько каналов зарегистрировано и сколько из них откалибровано. */
static void calCoverage(uint8_t& registered, uint8_t& calibrated) {
  registered = calCount;
  calibrated = 0;
  for (uint8_t i = 0; i < calCount; i++) if (calTable[i].valid) calibrated++;
}

static void calReset() {
  memset(calTable, 0, sizeof(calTable));
  memset(&calStats, 0, sizeof(calStats));
  calCount = 0;
}
