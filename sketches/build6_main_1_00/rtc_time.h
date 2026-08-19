// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// rtc_time.h — РЕАЛЬНОЕ ВРЕМЯ для прослеживаемости измерений
// Electrolyzer Na2SO4 · главный контроллер build3.main 1.0x
// ----------------------------------------------------------------------------
// ЗАКРЫВАЕТ (аудит §5): в прошивке НЕТ источника реального времени — только
// millis(). Следствия:
//   • «фискальный» журнал не содержит отметок времени -> протокол измерений
//     невозможно привязать к календарю (ГОСТ Р 8.596 требует документирования);
//   • автопроверка просрочки калибровки не работает (calExpired всегда false);
//   • при перезагрузке теряется временная шкала опыта.
//
// ТРИ ИСТОЧНИКА ВРЕМЕНИ, в порядке приоритета:
//   1) DS3231 (I2C 0x68) — аппаратные часы с батарейкой. Единственный вариант,
//      переживающий отключение питания. РЕКОМЕНДУЕТСЯ: установка автономная,
//      Wi-Fi работает в режиме AP и интернета не имеет.
//   2) Время, установленное оператором вручную (или фронтендом при подключении
//      браузера — у ПК время точное). Хранится в NVS + дрейфует по millis().
//   3) Нет времени — tsUnix = 0. Тогда всё, что зависит от календаря, честно
//      помечается как «время неизвестно», а НЕ подставляет фиктивную дату.
//
// ПРИНЦИП: лучше честное «время неизвестно», чем правдоподобная неверная дата
// в документе, который претендует на метрологическую прослеживаемость.
// ============================================================================
#pragma once

// BUILD5.01: версия заголовка. Скетч проверяет её на совпадение и выдаёт
// понятную ошибку, если рядом лежит файл от другой сборки. Без этой проверки
// рассогласование проявлялось как загадочное "X was not declared in this scope".
#define RTC_TIME_H_VERSION 600

#include <stdint.h>
#include <math.h>

#ifdef ARDUINO
  #include <driver/i2c.h>
  #include <Preferences.h>
#endif

static const uint8_t DS3231_ADDR = 0x68;

enum TimeSource : uint8_t { TS_NONE = 0, TS_MANUAL = 1, TS_RTC = 2 };

struct RtcState {
  TimeSource source = TS_NONE;
  bool     ds3231Present = false;
  bool     lostPower = false;      // DS3231 сообщил о сбое питания (OSF)
  uint32_t baseUnix = 0;           // опорная метка (UTC)
  uint32_t baseMillis = 0;         // millis() в момент опорной метки
  uint32_t lastSyncUnix = 0;
};
static RtcState rtcState;

// --------------------------- BCD helpers -----------------------------------
static inline uint8_t bcd2dec(uint8_t b) { return (uint8_t)((b >> 4) * 10 + (b & 0x0F)); }
static inline uint8_t dec2bcd(uint8_t d) { return (uint8_t)(((d / 10) << 4) | (d % 10)); }

// --------------------- календарь <-> unix (UTC) ----------------------------
// Алгоритм Howard Hinnant (days_from_civil) — корректен для всего диапазона.
static int32_t daysFromCivil(int32_t y, uint32_t m, uint32_t d) {
  y -= m <= 2;
  const int32_t era = (y >= 0 ? y : y - 399) / 400;
  const uint32_t yoe = (uint32_t)(y - era * 400);
  const uint32_t doy = (153u * (m + (m > 2 ? -3 : 9)) + 2u) / 5u + d - 1u;
  const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t)doe - 719468;
}
static void civilFromDays(int32_t z, int32_t &y, uint32_t &m, uint32_t &d) {
  z += 719468;
  const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  const uint32_t doe = (uint32_t)(z - era * 146097);
  const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int32_t yr = (int32_t)yoe + era * 400;
  const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const uint32_t mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp + (mp < 10 ? 3 : -9);
  y = yr + (m <= 2);
}
static uint32_t toUnix(uint16_t Y, uint8_t Mo, uint8_t D, uint8_t h, uint8_t mi, uint8_t s) {
  return (uint32_t)(daysFromCivil(Y, Mo, D) * 86400L + h * 3600L + mi * 60L + s);
}
static void fromUnix(uint32_t t, uint16_t &Y, uint8_t &Mo, uint8_t &D,
                     uint8_t &h, uint8_t &mi, uint8_t &s) {
  int32_t days = (int32_t)(t / 86400); uint32_t rem = t % 86400;
  int32_t y; uint32_t m, d; civilFromDays(days, y, m, d);
  Y = (uint16_t)y; Mo = (uint8_t)m; D = (uint8_t)d;
  h = (uint8_t)(rem / 3600); mi = (uint8_t)((rem % 3600) / 60); s = (uint8_t)(rem % 60);
}

#ifdef ARDUINO
// ------------------------------ DS3231 -------------------------------------
static bool ds3231Read(uint8_t reg, uint8_t *buf, size_t len) {
  return i2c_master_write_read_device((i2c_port_t)I2C_NUM_0, DS3231_ADDR,
                                      &reg, 1, buf, len, pdMS_TO_TICKS(30)) == ESP_OK;
}
static bool ds3231Write(uint8_t reg, const uint8_t *buf, size_t len) {
  uint8_t tmp[8]; if (len > 7) return false;
  tmp[0] = reg; memcpy(tmp + 1, buf, len);
  return i2c_master_write_to_device((i2c_port_t)I2C_NUM_0, DS3231_ADDR,
                                    tmp, len + 1, pdMS_TO_TICKS(30)) == ESP_OK;
}

static bool ds3231GetUnix(uint32_t &out) {
  uint8_t b[7];
  if (!ds3231Read(0x00, b, 7)) return false;
  uint8_t s  = bcd2dec(b[0] & 0x7F);
  uint8_t mi = bcd2dec(b[1] & 0x7F);
  uint8_t h  = bcd2dec(b[2] & 0x3F);          // предполагаем 24-часовой режим
  uint8_t D  = bcd2dec(b[4] & 0x3F);
  uint8_t Mo = bcd2dec(b[5] & 0x1F);
  uint16_t Y = 2000 + bcd2dec(b[6]);
  if (Mo < 1 || Mo > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || s > 59) return false;
  out = toUnix(Y, Mo, D, h, mi, s);
  return true;
}

static bool ds3231SetUnix(uint32_t t) {
  uint16_t Y; uint8_t Mo, D, h, mi, s;
  fromUnix(t, Y, Mo, D, h, mi, s);
  if (Y < 2000 || Y > 2099) return false;
  uint8_t b[7] = { dec2bcd(s), dec2bcd(mi), dec2bcd(h), 1,
                   dec2bcd(D), dec2bcd(Mo), dec2bcd((uint8_t)(Y - 2000)) };
  if (!ds3231Write(0x00, b, 7)) return false;
  // Сбросить флаг OSF (bit7 регистра статуса 0x0F) — питание восстановлено.
  uint8_t st;
  if (ds3231Read(0x0F, &st, 1)) { st &= ~0x80; ds3231Write(0x0F, &st, 1); }
  return true;
}

static Preferences prefsTime;

// Текущее время UTC. 0 = неизвестно (честно, без подстановки фиктивной даты).
static uint32_t nowUnix() {
  // DS3231 — источник истины, если он есть и не сообщал о сбое питания.
  if (rtcState.ds3231Present && !rtcState.lostPower) {
    uint32_t t;
    if (ds3231GetUnix(t) && t > 1700000000UL) {   // > 2023-11-14, защита от мусора
      rtcState.source = TS_RTC;
      return t;
    }
  }
  // Иначе — ручная база + ход по millis().
  if (rtcState.baseUnix > 0) {
    uint32_t elapsed = (millis() - rtcState.baseMillis) / 1000UL;
    return rtcState.baseUnix + elapsed;
  }
  return 0;   // времени нет
}

// Установка времени (от оператора или из браузера). Пишет и в DS3231.
static bool timeSetUnix(uint32_t t) {
  if (t < 1700000000UL) return false;
  rtcState.baseUnix = t;
  rtcState.baseMillis = millis();
  rtcState.lastSyncUnix = t;
  rtcState.source = TS_MANUAL;
  if (rtcState.ds3231Present && ds3231SetUnix(t)) {
    rtcState.lostPower = false;
    rtcState.source = TS_RTC;
  }
  prefsTime.begin("elxtime", false);
  prefsTime.putUInt("base", t);
  prefsTime.end();
  return true;
}

static void timeInit() {
  // Проверка присутствия DS3231 и флага сбоя питания.
  uint8_t st;
  if (ds3231Read(0x0F, &st, 1)) {
    rtcState.ds3231Present = true;
    rtcState.lostPower = (st & 0x80) != 0;
    Serial.printf("[TIME] DS3231 found, OSF=%d\n", rtcState.lostPower ? 1 : 0);
  } else {
    rtcState.ds3231Present = false;
    Serial.println("[TIME] DS3231 not found @0x68");
  }
  // Восстановление последней известной базы (для грубой оценки до синхронизации).
  prefsTime.begin("elxtime", true);
  uint32_t saved = prefsTime.getUInt("base", 0);
  prefsTime.end();
  if (saved > 1700000000UL) {
    rtcState.baseUnix = saved; rtcState.baseMillis = millis();
    rtcState.source = TS_MANUAL;
  }
  uint32_t t = nowUnix();
  if (t) {
    uint16_t Y; uint8_t Mo, D, h, mi, s; fromUnix(t, Y, Mo, D, h, mi, s);
    Serial.printf("[TIME] now = %04u-%02u-%02u %02u:%02u:%02u UTC (src=%s)\n",
                  Y, Mo, D, h, mi, s,
                  rtcState.source == TS_RTC ? "RTC" : "manual");
  } else {
    Serial.println("[TIME] UNKNOWN - records will be marked ts=0");
  }
}
#endif // ARDUINO

// ISO-8601 для отчётов и журнала. При неизвестном времени — пустая строка.
static void isoFromUnix(uint32_t t, char *out, size_t len) {
  if (!t) { if (len) out[0] = 0; return; }   // пусто, а не фиктивная дата
  uint16_t Y; uint8_t Mo, D, h, mi, s; fromUnix(t, Y, Mo, D, h, mi, s);
  snprintf(out, len, "%04u-%02u-%02uT%02u:%02u:%02uZ", Y, Mo, D, h, mi, s);
}

static const char* timeSourceStr() {
  return rtcState.source == TS_RTC ? "rtc"
       : rtcState.source == TS_MANUAL ? "manual" : "none";
}
