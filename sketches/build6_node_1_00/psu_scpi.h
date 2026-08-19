// [build6.00] Electrolyzer Na2SO4 — Build 6 / объединённый узел
// ============================================================================
// psu_scpi.h — ДРАЙВЕР БЛОКА ПИТАНИЯ OWON SPE (протокол SCPI)
// ----------------------------------------------------------------------------
// ТРЕБОВАНИЯ ТЗ: P-01, P-02, P-05.
//
// ЧТО ПЕРЕНЕСЕНО ИЗ BUILD 5 И ПОЧЕМУ ЭТО ЦЕННО
//   Формат ответа `MEAS:ALL:INFO?` у OWON SPE не документирован внятно и был
//   выяснен на реальном приборе:
//       "5.010,0.000,0.000,OFF,OFF,OFF,1"
//        V     I     P     OV  OC  OT  MODE
//   MODE: 0=STBY 1=CV 2=CC 3=FAIL. Разделитель — ЗАПЯТАЯ.
//   Такое знание дорого достаётся и легко теряется при переписывании,
//   поэтому оно зафиксировано здесь и покрыто тестами.
//
// ГЛАВНОЕ ОТЛИЧИЕ ОТ BUILD 5
//   Там разбор ответа был вплетён в обработчик приёма и не мог проверяться
//   без железа. Любая правка формата означала выезд к стенду. Здесь парсер —
//   ЧИСТАЯ функция: строка на входе, структура на выходе, никаких глобальных
//   состояний и обращений к железу. Проверяется на хосте.
//
// ПОЧЕМУ ЭТО ВАЖНО ДЛЯ БЕЗОПАСНОСТИ
//   По полям OV/OC/OT принимаются решения о блокировке, а по MODE — вывод
//   о том, работает ли ячейка в режиме стабилизации тока. Ошибка разбора
//   привела бы к тому, что авария БП осталась бы незамеченной.
// ============================================================================
#pragma once

#define PSU_SCPI_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

// Пределы. Дублируют главный контроллер намеренно: искажение при передаче
// не должно дойти до ячейки, а узел — последний рубеж перед железом.
#define PSU_VOLT_MAX 30.0f
#define PSU_CURR_MAX 3.0f

enum PsuMode : uint8_t { PSU_STBY = 0, PSU_CV = 1, PSU_CC = 2, PSU_FAIL = 3, PSU_UNKNOWN = 9 };
static const char* PSU_MODE_NAME[10] = {
  "STBY","CV","CC","FAIL","?","?","?","?","?","--"
};

struct PsuReading {
  float   volt = NAN;
  float   curr = NAN;
  float   power = NAN;
  bool    faultOV = false, faultOC = false, faultOT = false;
  uint8_t mode = PSU_UNKNOWN;
  bool    valid = false;      // разбор удался
  uint8_t fields = 0;         // сколько полей распознано
};

/** Флаг вида "ON"/"OFF"/"1"/"0". */
static bool psuParseFlag(const char* t) {
  if (!t) return false;
  while (*t == ' ') t++;
  if (t[0] == '1') return true;
  if ((t[0] == 'O' || t[0] == 'o') && (t[1] == 'N' || t[1] == 'n')) return true;
  return false;
}

/**
 * Разбор ответа MEAS:ALL:INFO?
 * Формат OWON SPE: V,I,P,OV,OC,OT,MODE
 *
 * Частичный ответ (обрыв связи на середине) НЕ считается валидным целиком:
 * поля заполняются по мере разбора, но флаг valid ставится только при
 * наличии хотя бы V,I,P. Иначе оператор увидел бы «ток 0» вместо «нет связи».
 */
static PsuReading psuParseAllInfo(const char* line) {
  PsuReading r;
  if (!line || !*line) return r;

  char buf[128];
  strncpy(buf, line, sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;

  char* save = nullptr;
  char* tok = strtok_r(buf, ",", &save);
  uint8_t idx = 0;
  while (tok) {
    while (*tok == ' ') tok++;
    switch (idx) {
      case 0: r.volt  = (float)atof(tok); break;
      case 1: r.curr  = (float)atof(tok); break;
      case 2: r.power = (float)atof(tok); break;
      case 3: r.faultOV = psuParseFlag(tok); break;
      case 4: r.faultOC = psuParseFlag(tok); break;
      case 5: r.faultOT = psuParseFlag(tok); break;
      case 6: {
        int m = atoi(tok);
        r.mode = (m >= 0 && m <= 3) ? (uint8_t)m : PSU_UNKNOWN;
        break;
      }
      default: break;
    }
    idx++;
    tok = strtok_r(nullptr, ",", &save);
  }
  r.fields = idx;
  // Минимум для доверия — три первых поля. Меньше означает обрыв.
  r.valid = (idx >= 3) && isfinite(r.volt) && isfinite(r.curr);
  return r;
}

/** Ответ на *IDN? — признак того, что на линии именно OWON SPE. */
static bool psuIsIdnLine(const char* line) {
  if (!line) return false;
  return strstr(line, "OWON") != nullptr || strstr(line, "SPE") != nullptr;
}

/** Ожидает ли команда ответа (есть '?'). */
static bool psuExpectsResponse(const char* cmd) {
  return cmd && strchr(cmd, '?') != nullptr;
}

/**
 * Сборка команды уставки с ограничением.
 * Возвращает false, если значение непригодно — NaN не должен дойти до SCPI:
 * "VOLT nan" прибор истолкует непредсказуемо.
 */
static bool psuBuildSetVolt(float v, char* out, size_t outLen) {
  if (!out || !outLen || !isfinite(v)) return false;
  if (v < 0) v = 0;
  if (v > PSU_VOLT_MAX) v = PSU_VOLT_MAX;
  snprintf(out, outLen, "VOLT %.3f", (double)v);
  return true;
}
static bool psuBuildSetCurr(float a, char* out, size_t outLen) {
  if (!out || !outLen || !isfinite(a)) return false;
  if (a < 0) a = 0;
  if (a > PSU_CURR_MAX) a = PSU_CURR_MAX;
  snprintf(out, outLen, "CURR %.3f", (double)a);
  return true;
}

/** Расхождение тока БП и независимого INA226, % (P-05).
 *  NAN, если сверка невозможна: на малых токах шум делает её бессмысленной. */
static float psuCurrentDiscrepancyPct(float psuI, float inaI) {
  if (!isfinite(psuI) || !isfinite(inaI)) return NAN;
  if (fabsf(psuI) < 0.01f) return NAN;
  return (inaI - psuI) / psuI * 100.0f;
}

/** Признак недостоверности измерительного канала БП.
 *  Порог 5 % — из ТЗ (P-05). Расхождение больше означает, что одному из
 *  каналов верить нельзя, и оператор обязан это увидеть. */
static bool psuDiscrepancyAlarm(float pct) {
  return isfinite(pct) && fabsf(pct) > 5.0f;
}

// ---------------------------------------------------------------------------
// Последовательность опроса. Вынесена таблицей: порядок влияет на нагрузку
// шины, а MEAS:ALL:INFO? даёт V, I, P и аварии одним запросом вместо четырёх.
// ---------------------------------------------------------------------------
static const char* PSU_POLL_SEQ[] = { "MEAS:ALL:INFO?", "VOLT?", "CURR?", "OUTP?" };
static const uint8_t PSU_POLL_COUNT = sizeof(PSU_POLL_SEQ) / sizeof(PSU_POLL_SEQ[0]);

/** Команда очередного шага опроса. Кольцевой обход. */
static const char* psuPollStep(uint32_t step) {
  return PSU_POLL_SEQ[step % PSU_POLL_COUNT];
}
