// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// process_safety.h — ТЕХНОЛОГИЧЕСКИЕ БЛОКИРОВКИ ПРОЦЕССА
// ----------------------------------------------------------------------------
// Перенесён из Build 5 ПОСЛЕ РЕВИЗИИ. Логика подтверждения по времени и
// детект теплового разгона сохранены — они доказали работоспособность
// (в Build 5 разгон был пойман при 38 °C, на 17 °C раньше уставки 55 °C).
//
// ЧТО ИЗМЕНЕНО И ПОЧЕМУ
//
// 1) РАЗЛИЧАЮТСЯ ТРИ СОСТОЯНИЯ ДАТЧИКА, А НЕ ДВА.
//    Build 5 проверял расход так:
//        if (!isfinite(fmin)) -> TRIP "flow unmeasured"
//    Там расходомеры были смонтированы всегда, и отсутствие данных означало
//    отказ. В Build 6 датчики докупаются постепенно (E-06): расходомера может
//    не быть ФИЗИЧЕСКИ. Старая логика сделала бы стенд неработоспособным до
//    полного оснащения либо вынудила отключить проверку целиком, потеряв
//    защиту. Теперь:
//        смонтирован + данные идут  -> штатная проверка
//        смонтирован + данных нет   -> АВАРИЯ (отказ канала)
//        не смонтирован             -> работа без него, факт зафиксирован
//
// 2) ГИСТЕРЕЗИС ЗАДАН В ФИЗИЧЕСКИХ ЕДИНИЦАХ.
//    Build 5: `tempTripC - tempTripC*hystFrac*0.1` = 54.175 °C при уставке 55.
//    Возврат через 0.83 °C — дребезг у порога, а коэффициент 0.1 ничем не
//    обоснован. Теперь гистерезис задаётся прямо в °C и мл/мин.
//
// 3) УСТАВКИ ЗАГРУЖАЮТСЯ ИЗ КОНФИГУРАЦИИ (требование ТЗ).
//    Значения по умолчанию консервативны, но не универсальны: их положено
//    подбирать под конкретную мембрану. Перепрошивка для этого не нужна.
//
// ПРИНЦИП, СОХРАНЁННЫЙ ИЗ BUILD 5
//    Наивное `if (flow < MIN) stop()` остановило бы часовой опыт на первом
//    же потерянном кадре. Поэтому: пусковая задержка, подтверждение по
//    времени и гистерезис возврата.
// ============================================================================
#pragma once

#define PROCESS_SAFETY_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

// ---------------------------------------------------------------------------
// Уставки. Подбираются под конкретную ячейку и мембрану; хранятся в NVS.
// ---------------------------------------------------------------------------
struct SafetyLimits {
  // --- расход, мл/мин ---
  float    flowMinMlMin      = 5.0f;
  float    flowWarnMlMin     = 10.0f;
  float    flowHystMlMin     = 2.0f;    // явный гистерезис вместо доли
  // --- температура, °C ---
  float    tempWarnC         = 45.0f;
  float    tempTripC         = 55.0f;
  float    tempHystC         = 3.0f;    // явный гистерезис в градусах
  float    tempRateTripCPerMin = 10.0f;
  // --- тайминги подтверждения, мс ---
  uint32_t startupGraceMs    = 20000;   // перистальтика выходит на режим
  uint32_t flowConfirmMs     = 5000;
  uint32_t tempConfirmMs     = 3000;
  uint32_t nodeLostMs        = 15000;
};
static SafetyLimits safety;

// Что физически смонтировано. Заполняется по маске каналов от узла (E-03):
// система не может требовать данных от датчика, которого нет.
struct SafetyEquip {
  bool hasFlow = false;
  bool hasTemp = false;
  // Разрешение работать без датчика — осознанное решение оператора,
  // фиксируемое в журнале. По умолчанию запрещено: молча идти вслепую нельзя.
  bool allowNoFlow = false;
  bool allowNoTemp = false;
};
static SafetyEquip equip;

enum SafetyLevel : uint8_t { SAFE_OK = 0, SAFE_WARN = 1, SAFE_TRIP = 2 };
static const char* SAFE_LEVEL_NAME[3] = { "OK", "WARN", "TRIP" };

struct SafetyState {
  uint8_t  level = SAFE_OK;
  char     reason[32] = "";
  char     detail[64] = "";
  uint32_t flowLowSinceMs = 0;
  uint32_t tempHighSinceMs = 0;
  uint32_t runStartMs = 0;
  float    lastTempC = NAN;
  uint32_t lastTempMs = 0;
  float    tempRateCPerMin = NAN;
  uint32_t warnCount = 0, tripCount = 0;
  bool     graceActive = false;
};
static SafetyState safetyState;

static void safetyResetOnStart(uint32_t nowMs) {
  safetyState.level = SAFE_OK;
  safetyState.reason[0] = safetyState.detail[0] = 0;
  safetyState.flowLowSinceMs = safetyState.tempHighSinceMs = 0;
  safetyState.runStartMs = nowMs;
  safetyState.lastTempC = NAN;
  safetyState.lastTempMs = 0;
  safetyState.tempRateCPerMin = NAN;
  safetyState.graceActive = true;
}

static void safetySet(uint8_t lv, const char* reason, const char* detail) {
  safetyState.level = lv;
  snprintf(safetyState.reason, sizeof(safetyState.reason), "%s", reason);
  snprintf(safetyState.detail, sizeof(safetyState.detail), "%s", detail ? detail : "");
  if (lv == SAFE_WARN) safetyState.warnCount++;
  if (lv == SAFE_TRIP) safetyState.tripCount++;
}

/**
 * Обновление скорости роста температуры.
 * Сглаживание 0.7/0.3: одиночный выброс АЦП не должен выглядеть разгоном,
 * но реальный разгон обнаруживается за единицы секунд.
 */
static void safetyUpdateTempRate(float tC, uint32_t nowMs) {
  if (!isfinite(tC)) return;
  if (safetyState.lastTempMs == 0) {
    safetyState.lastTempC = tC;
    safetyState.lastTempMs = nowMs;
    return;
  }
  uint32_t dt = nowMs - safetyState.lastTempMs;
  if (dt < 2000) return;                       // слишком короткий интервал — шум
  float rate = (tC - safetyState.lastTempC) / (dt / 60000.0f);
  safetyState.tempRateCPerMin = isfinite(safetyState.tempRateCPerMin)
      ? (0.7f * safetyState.tempRateCPerMin + 0.3f * rate)
      : rate;
  safetyState.lastTempC = tC;
  safetyState.lastTempMs = nowMs;
}

// ---------------------------------------------------------------------------
// Оценка одного параметра с учётом того, смонтирован ли датчик.
// Вынесена отдельно: именно здесь живёт различие трёх состояний.
// ---------------------------------------------------------------------------
enum SensorVerdict : uint8_t {
  SV_OK = 0,        // данные есть, значение в норме
  SV_LOW,           // данные есть, значение вне нормы
  SV_FAILED,        // датчик смонтирован, но данных нет -> отказ канала
  SV_ABSENT_OK,     // датчика нет, работа без него разрешена оператором
  SV_ABSENT_BLOCK,  // датчика нет и работа без него НЕ разрешена
};

static uint8_t safetyJudge(bool mounted, bool allowMissing,
                           float value, float minValue) {
  if (!mounted) return allowMissing ? SV_ABSENT_OK : SV_ABSENT_BLOCK;
  if (!isfinite(value)) return SV_FAILED;      // смонтирован, но молчит
  return (value < minValue) ? SV_LOW : SV_OK;
}

/**
 * ОСНОВНАЯ ПРОВЕРКА. Вызывать периодически при идущем опыте.
 * Возврат: true -> требуется остановить опыт.
 *
 * nodeFresh   — кадры от узла приходят;
 * sinceNodeMs — сколько прошло с последнего кадра;
 * flowMin     — минимальный из расходов (NAN если нет данных);
 * tempMax     — максимальная температура (NAN если нет данных).
 */
static bool safetyCheckDuringRun(bool nodeOnline, uint32_t sinceNodeMs,
                                 float flowMin, float tempMax, uint32_t nowMs) {
  bool inGrace = (nowMs - safetyState.runStartMs) < safety.startupGraceMs;
  safetyState.graceActive = inGrace;

  // ---- 1) Потеря узла = слепой режим ----
  // Без этого опыт продолжался бы вслепую: цели по pH молча пропускались,
  // расход и температура не проверялись вовсе.
  if (!nodeOnline || sinceNodeMs > safety.nodeLostMs) {
    char d[64];
    snprintf(d, sizeof(d), "no frames for %lus", (unsigned long)(sinceNodeMs / 1000));
    safetySet(SAFE_TRIP, "sensor node lost", d);
    return true;
  }

  // ---- 2) Температура ----
  uint8_t tv = safetyJudge(equip.hasTemp, equip.allowNoTemp, tempMax, -1e30f);
  if (tv == SV_ABSENT_BLOCK) {
    safetySet(SAFE_TRIP, "no temp sensor", "mount sensor or allow explicitly");
    return true;
  }
  if (tv == SV_FAILED) {
    safetySet(SAFE_TRIP, "temp channel failed", "sensor mounted but silent");
    return true;
  }
  if (tv != SV_ABSENT_OK && isfinite(tempMax)) {
    safetyUpdateTempRate(tempMax, nowMs);

    if (tempMax >= safety.tempTripC) {
      if (safetyState.tempHighSinceMs == 0) safetyState.tempHighSinceMs = nowMs;
      if (nowMs - safetyState.tempHighSinceMs >= safety.tempConfirmMs) {
        char d[64];
        snprintf(d, sizeof(d), "T=%.1fC >= %.1fC", (double)tempMax, (double)safety.tempTripC);
        safetySet(SAFE_TRIP, "overtemp", d);
        return true;
      }
    } else if (tempMax < safety.tempTripC - safety.tempHystC) {
      safetyState.tempHighSinceMs = 0;         // уверенно вернулись в норму
    }

    // Разгон: температура ниже уставки, но растёт быстро. Признак потери
    // охлаждения или замыкания по электролиту. В Build 5 этот механизм
    // поймал разгон при 38 °C — на 17 °C раньше срабатывания по уровню.
    if (!inGrace && isfinite(safetyState.tempRateCPerMin) &&
        safetyState.tempRateCPerMin > safety.tempRateTripCPerMin) {
      char d[64];
      snprintf(d, sizeof(d), "dT/dt=%.1fC/min", (double)safetyState.tempRateCPerMin);
      safetySet(SAFE_TRIP, "temp runaway", d);
      return true;
    }
  }

  // ---- 3) Расход ----
  uint8_t fv = safetyJudge(equip.hasFlow, equip.allowNoFlow, flowMin, safety.flowMinMlMin);
  if (fv == SV_ABSENT_BLOCK) {
    safetySet(SAFE_TRIP, "no flow sensor", "mount sensor or allow explicitly");
    return true;
  }
  if (!inGrace && fv == SV_FAILED) {
    if (safetyState.flowLowSinceMs == 0) safetyState.flowLowSinceMs = nowMs;
    if (nowMs - safetyState.flowLowSinceMs >= safety.flowConfirmMs) {
      safetySet(SAFE_TRIP, "flow channel failed", "sensor mounted but silent");
      return true;
    }
  } else if (!inGrace && fv == SV_LOW) {
    if (safetyState.flowLowSinceMs == 0) safetyState.flowLowSinceMs = nowMs;
    if (nowMs - safetyState.flowLowSinceMs >= safety.flowConfirmMs) {
      char d[64];
      snprintf(d, sizeof(d), "flow=%.1f < %.1f ml/min",
               (double)flowMin, (double)safety.flowMinMlMin);
      safetySet(SAFE_TRIP, "flow lost", d);
      return true;
    }
  } else if (fv == SV_OK && flowMin > safety.flowMinMlMin + safety.flowHystMlMin) {
    safetyState.flowLowSinceMs = 0;
  }

  // ---- 4) Предупреждения ----
  // Порядок важен: сначала сбрасываем состояние, затем расставляем warn'ы
  // по возрастанию значимости. В первой версии этого модуля ветка else-if
  // затирала предупреждение о работе без датчика, когда температура и расход
  // были в норме, — оператор переставал видеть, что защита снижена.
  if (safetyState.level != SAFE_TRIP) {
    safetyState.level = SAFE_OK;
    safetyState.reason[0] = safetyState.detail[0] = 0;
  }

  // Работа без датчика — не норма, а осознанный компромисс. Показывается
  // ПОСТОЯННО, а не один раз при старте, и не заглушается нормальными
  // значениями остальных параметров.
  if (fv == SV_ABSENT_OK || tv == SV_ABSENT_OK)
    safetySet(SAFE_WARN, "reduced protection", "running without a sensor");

  // Конкретные предупреждения важнее общего: они называют параметр.
  if (tv == SV_OK && isfinite(tempMax) && tempMax >= safety.tempWarnC) {
    char d[64];
    snprintf(d, sizeof(d), "T=%.1fC", (double)tempMax);
    safetySet(SAFE_WARN, "temp high", d);
  } else if (fv == SV_OK && flowMin < safety.flowWarnMlMin) {
    char d[64];
    snprintf(d, sizeof(d), "flow=%.1f ml/min", (double)flowMin);
    safetySet(SAFE_WARN, "low flow", d);
  }
  return false;
}

/** Гейт пуска: проверка ДО подачи напряжения. */
static bool safetyCanStart(bool nodeOnline, float flowMin, float tempMax,
                           char* why, size_t whyLen) {
  auto no = [&](const char* m) { if (why && whyLen) snprintf(why, whyLen, "%s", m); return false; };
  if (why && whyLen) why[0] = 0;

  if (!nodeOnline) return no("measurement node offline");
  if (!equip.hasTemp && !equip.allowNoTemp) return no("no temperature sensor");
  if (!equip.hasFlow && !equip.allowNoFlow) return no("no flow sensor");
  if (equip.hasTemp && isfinite(tempMax) && tempMax >= safety.tempWarnC)
    return no("temperature already high");
  // Расход до пуска насосов может быть нулевым — это нормально,
  // поэтому здесь он не проверяется: для того и есть пусковая задержка.
  (void)flowMin;
  return true;
}

static const char* safetyLevelStr() { return SAFE_LEVEL_NAME[safetyState.level]; }

static void safetyReset() {
  safetyState = SafetyState();
  equip = SafetyEquip();
}
