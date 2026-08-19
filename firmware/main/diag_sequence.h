// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// diag_sequence.h — АВТОМАТИЗАЦИЯ ДИАГНОСТИЧЕСКОГО ПРОГОНА
// ----------------------------------------------------------------------------
// ЗАЧЕМ. diagnostics.h умеет РАЗБИРАТЬ результаты прогона, но не проводить
// его. Оператору приходилось бы вручную засекать время отклика секундомером
// и считать крутизну на калькуляторе. Этот модуль ведёт процедуру по шагам.
//
// *** ЧТО АВТОМАТИЗИРУЕТСЯ, А ЧТО НЕТ ***
// Погружение электрода в раствор автоматизировать нечем — это делает
// человек. Значит модуль не «управляет прогоном», а ВЕДЁТ его: говорит, что
// сделать, ждёт подтверждения, сам измеряет то, что умеет измерить точнее
// человека, и не даёт пропустить шаг.
//
// *** КЛЮЧЕВОЕ ИЗМЕРЕНИЕ: ВРЕМЯ ОТКЛИКА ***
// t90 — время выхода на 90 % перепада при переносе из буфера 4.01 в 9.18.
// Человек с секундомером определит его с точностью ±3 с и субъективно
// («вроде остановилось»). Прошивка засекает по объективному критерию и
// с точностью до периода опроса. Это независимый признак износа, часто
// заметный РАНЬШЕ дрейфа: мембрана загрязняется прежде, чем деградирует.
//
// *** ПОЧЕМУ СТАБИЛИЗАЦИЯ ОПРЕДЕЛЯЕТСЯ ПО ПРОИЗВОДНОЙ, А НЕ ПО ТАЙМЕРУ ***
// Фиксированное ожидание («жди 60 с») либо тратит время на быстром
// электроде, либо обрезает медленный. Критерий по скорости изменения
// адаптивен: показание считается установившимся, когда дрейф за окно
// наблюдения меньше порога.
// ============================================================================
#pragma once

#define DIAG_SEQUENCE_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#define DS_NERNST_25C     0.059159f
// Показание считается установившимся, когда изменение за окно меньше этого.
#define DS_STABLE_MV      0.2f
#define DS_STABLE_WINDOW  10        // отсчётов в окне (при 1 Гц = 10 с)
#define DS_TIMEOUT_S      300       // предел ожидания стабилизации
#define DS_NOISE_SAMPLES  30        // сколько отсчётов на оценку шума

// Шаги процедуры. Порядок не произволен: сначала то, что не требует
// перестановки электрода, потом переносы.
enum DiagStep : uint8_t {
  DS_IDLE = 0,
  DS_NOISE_CHECK,      // электрод в буфере, не трогать: измеряем шум ТРАКТА
  DS_BUFFER_LOW,       // буфер 4.01
  DS_BUFFER_MID,       // буфер 6.86 — контроль линейности
  DS_BUFFER_HIGH,      // буфер 9.18, попутно измеряется t90
  DS_ALKALI,           // 0.01 M NaOH — рабочая область католита
  DS_DRIFT_WATCH,      // выдержка для оценки дрейфа
  DS_DONE,
  DS_STEP_COUNT
};

static const char* DS_STEP_NAME[DS_STEP_COUNT] = {
  "не запущен",
  "измерение шума тракта (электрод не трогать)",
  "буфер 4.01",
  "буфер 6.86",
  "буфер 9.18 (замер времени отклика)",
  "0.01 M NaOH (рабочая область)",
  "выдержка для оценки дрейфа",
  "прогон завершён"
};

// Указание оператору на каждом шаге.
static const char* DS_STEP_ACTION[DS_STEP_COUNT] = {
  "",
  "оставьте электрод в буфере неподвижно, не касайтесь кабеля",
  "промойте дистиллятом, промокните, погрузите в буфер 4.01",
  "промойте дистиллятом, промокните, погрузите в буфер 6.86",
  "промойте дистиллятом, промокните, погрузите в буфер 9.18",
  "промойте, погрузите в свежий 0.01 M NaOH (готовить перед употреблением)",
  "оставьте в последнем растворе, идёт наблюдение дрейфа",
  ""
};

// Эталонные значения растворов.
static const float DS_PH_LOW  = 4.01f;
static const float DS_PH_MID  = 6.86f;
static const float DS_PH_HIGH = 9.18f;
static const float DS_PH_ALK  = 11.90f;   // 0.01 M NaOH при 25 °C

struct DiagSeqState {
  uint8_t  step;
  uint8_t  waitingConfirm;    // ждём подтверждения оператора о погружении
  uint32_t stepStartSec;
  uint32_t sampleCount;

  // накопление в текущем шаге
  float    buf[DS_STABLE_WINDOW];
  uint8_t  bufFill;
  float    firstValueMv;      // значение в момент начала шага
  float    targetMv;          // ожидаемое установившееся (для расчёта t90)
  float    lastMv;

  // результаты шагов
  float    mvLow, mvMid, mvHigh, mvAlk;
  float    noiseMv;
  float    t90Sec;
  float    driftStartMv;
  uint32_t driftStartSec;
  float    driftMvPerDay;
  uint8_t  haveLow, haveMid, haveHigh, haveAlk, haveNoise, haveT90, haveDrift;

  char     message[160];
};

static DiagSeqState ds;

static void dsReset() {
  memset(&ds, 0, sizeof(ds));
  ds.step = DS_IDLE;
  ds.t90Sec = NAN;
  ds.noiseMv = NAN;
  ds.driftMvPerDay = NAN;
}

/** Запуск процедуры. */
static void dsStart(uint32_t nowSec) {
  dsReset();
  ds.step = DS_NOISE_CHECK;
  ds.stepStartSec = nowSec;
  ds.waitingConfirm = 1;
  snprintf(ds.message, sizeof(ds.message), "%s", DS_STEP_ACTION[DS_NOISE_CHECK]);
}

/** Оператор подтвердил, что выполнил указание шага. */
static bool dsConfirm(uint32_t nowSec) {
  if (ds.step == DS_IDLE || ds.step == DS_DONE) return false;
  if (!ds.waitingConfirm) return false;
  ds.waitingConfirm = 0;
  ds.stepStartSec = nowSec;
  ds.sampleCount = 0;
  ds.bufFill = 0;
  ds.firstValueMv = NAN;
  return true;
}

/** Установилось ли показание: разброс в окне меньше порога. */
static bool dsIsStable() {
  if (ds.bufFill < DS_STABLE_WINDOW) return false;
  float mn = ds.buf[0], mx = ds.buf[0];
  for (uint8_t i = 1; i < DS_STABLE_WINDOW; i++) {
    if (ds.buf[i] < mn) mn = ds.buf[i];
    if (ds.buf[i] > mx) mx = ds.buf[i];
  }
  return (mx - mn) < DS_STABLE_MV;
}

/** Среднее по окну. */
static float dsWindowMean() {
  if (ds.bufFill == 0) return NAN;
  float s = 0.0f;
  uint8_t n = (ds.bufFill < DS_STABLE_WINDOW) ? ds.bufFill : DS_STABLE_WINDOW;
  for (uint8_t i = 0; i < n; i++) s += ds.buf[i];
  return s / n;
}

/** СКО по окну — для оценки шума тракта. */
static float dsWindowSd() {
  uint8_t n = (ds.bufFill < DS_STABLE_WINDOW) ? ds.bufFill : DS_STABLE_WINDOW;
  if (n < 2) return NAN;
  float m = dsWindowMean(), ss = 0.0f;
  for (uint8_t i = 0; i < n; i++) { float d = ds.buf[i] - m; ss += d * d; }
  return sqrtf(ss / (n - 1));
}

static void dsAdvance(uint32_t nowSec) {
  uint8_t next = (uint8_t)(ds.step + 1);
  if (next >= DS_DONE) {
    ds.step = DS_DONE;
    snprintf(ds.message, sizeof(ds.message), "прогон завершён, результаты готовы");
    return;
  }
  ds.step = next;
  ds.waitingConfirm = 1;
  ds.stepStartSec = nowSec;
  ds.bufFill = 0;
  ds.sampleCount = 0;
  snprintf(ds.message, sizeof(ds.message), "%s", DS_STEP_ACTION[next]);
}

/**
 * Приём очередного отсчёта, мВ. Вызывается с частотой опроса.
 *
 * Возвращает true, если шаг завершён и процедура перешла к следующему.
 *
 * ЗАМЕР t90 ВЫПОЛНЯЕТСЯ ПОПУТНО на шаге DS_BUFFER_HIGH: перепад известен
 * (от установившегося в 4.01 до установившегося в 9.18), поэтому 90 %
 * рубеж вычисляется на лету. Отдельного шага для этого не нужно.
 */
static bool dsFeed(float mv, uint32_t nowSec) {
  if (ds.step == DS_IDLE || ds.step == DS_DONE || ds.waitingConfirm) return false;
  if (!isfinite(mv)) return false;

  ds.lastMv = mv;
  ds.sampleCount++;
  if (!isfinite(ds.firstValueMv)) ds.firstValueMv = mv;

  // кольцевое окно
  if (ds.bufFill < DS_STABLE_WINDOW) {
    ds.buf[ds.bufFill++] = mv;
  } else {
    for (uint8_t i = 1; i < DS_STABLE_WINDOW; i++) ds.buf[i-1] = ds.buf[i];
    ds.buf[DS_STABLE_WINDOW-1] = mv;
  }

  uint32_t elapsed = nowSec - ds.stepStartSec;

  // --- шаг наблюдения дрейфа: длительность фиксирована, не по стабильности ---
  if (ds.step == DS_DRIFT_WATCH) {
    if (ds.driftStartSec == 0) { ds.driftStartSec = nowSec; ds.driftStartMv = mv; }
    if (elapsed >= 600) {                       // 10 минут наблюдения
      float dmv = mv - ds.driftStartMv;
      float hours = (float)(nowSec - ds.driftStartSec) / 3600.0f;
      ds.driftMvPerDay = (hours > 0.0f) ? dmv / hours * 24.0f : NAN;
      ds.haveDrift = 1;
      dsAdvance(nowSec);
      return true;
    }
    return false;
  }

  // --- замер времени отклика на переходе в буфер 9.18 ---
  if (ds.step == DS_BUFFER_HIGH && ds.haveLow && !ds.haveT90) {
    // ожидаемый перепад: теоретический между 4.01 и 9.18
    float span = (DS_PH_LOW - DS_PH_HIGH) * DS_NERNST_25C * 1000.0f;
    float reached = mv - ds.mvLow;
    if (fabsf(span) > 1.0f && fabsf(reached) >= 0.9f * fabsf(span)) {
      ds.t90Sec = (float)elapsed;
      ds.haveT90 = 1;
    }
  }

  if (dsIsStable()) {
    float m = dsWindowMean();
    switch (ds.step) {
      case DS_NOISE_CHECK: ds.noiseMv = dsWindowSd(); ds.haveNoise = 1; break;
      case DS_BUFFER_LOW:  ds.mvLow  = m; ds.haveLow  = 1; break;
      case DS_BUFFER_MID:  ds.mvMid  = m; ds.haveMid  = 1; break;
      case DS_BUFFER_HIGH: ds.mvHigh = m; ds.haveHigh = 1;
                           if (!ds.haveT90) { ds.t90Sec = (float)elapsed; ds.haveT90 = 1; }
                           break;
      case DS_ALKALI:      ds.mvAlk  = m; ds.haveAlk  = 1; break;
      default: break;
    }
    dsAdvance(nowSec);
    return true;
  }

  // Защита от зависания на неустановившемся показании.
  if (elapsed > DS_TIMEOUT_S) {
    float m = dsWindowMean();
    switch (ds.step) {
      case DS_NOISE_CHECK: ds.noiseMv = dsWindowSd(); ds.haveNoise = 1; break;
      case DS_BUFFER_LOW:  ds.mvLow  = m; ds.haveLow  = 1; break;
      case DS_BUFFER_MID:  ds.mvMid  = m; ds.haveMid  = 1; break;
      case DS_BUFFER_HIGH: ds.mvHigh = m; ds.haveHigh = 1;
                           if (!ds.haveT90) { ds.t90Sec = (float)DS_TIMEOUT_S; ds.haveT90 = 1; }
                           break;
      case DS_ALKALI:      ds.mvAlk  = m; ds.haveAlk  = 1; break;
      default: break;
    }
    snprintf(ds.message, sizeof(ds.message),
             "показание не установилось за %d с — принято последнее; "
             "вероятен изношенный электрод", DS_TIMEOUT_S);
    dsAdvance(nowSec);
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// РАСЧЁТ ХАРАКТЕРИСТИК ПО ИТОГАМ ПРОГОНА
// ---------------------------------------------------------------------------
struct DiagSeqResult {
  float offsetMv;       // смещение в точке pH 7 (по экстраполяции)
  float slopePct;       // крутизна в процентах от теоретической
  float linearityMv;    // отклонение средней точки от прямой
  float alkaliErrPh;    // ошибка в щелочной области
  float t90Sec;
  float noiseMv;
  float driftMvPerDay;
  uint8_t complete;
  // 0 = полярность обратная: перепутаны буферы либо инвертирован вход.
  // Отдельный признак нужен, чтобы не спутать это с падением крутизны.
  uint8_t polarityOk;
};

/**
 * Обработка результатов.
 *
 * Крутизна считается по КРАЙНИМ точкам (4.01 и 9.18), а средняя (6.86)
 * используется для проверки линейности. Это стандартный приём: по двум
 * точкам прямая проводится всегда, и отклонение третьей — единственный
 * способ увидеть, что характеристика перестала быть прямой.
 */
static DiagSeqResult dsCompute(float tempC) {
  DiagSeqResult r; memset(&r, 0, sizeof(r));
  r.offsetMv = r.slopePct = r.linearityMv = r.alkaliErrPh = NAN;
  r.t90Sec = ds.t90Sec; r.noiseMv = ds.noiseMv; r.driftMvPerDay = ds.driftMvPerDay;

  if (!ds.haveLow || !ds.haveHigh) return r;
  r.complete = (ds.haveLow && ds.haveMid && ds.haveHigh) ? 1 : 0;

  float S = DS_NERNST_25C;
  if (isfinite(tempC)) S = 0.19841e-3f * (273.15f + tempC);
  float theorMv = S * 1000.0f;

  // ЗНАК КРУТИЗНЫ. У стеклянного электрода потенциал ПАДАЕТ с ростом pH,
  // поэтому measSlopeMv отрицателен, и прямое деление на теоретическую
  // крутизну даёт −100 %. Тест это поймал.
  //
  // Брать модуль сразу нельзя: тогда перепутанные местами буферы (оператор
  // погрузил в 9.18 вместо 4.01) дали бы те же 100 %, и грубая ошибка
  // процедуры прошла бы незамеченной. Поэтому знак проверяется отдельно,
  // а в slopePct возвращается величина со знаком «правильности»:
  // положительная при нормальной полярности, отрицательная при обратной.
  float dPh = DS_PH_LOW - DS_PH_HIGH;                 // отрицательный
  float measSlopeMv = (ds.mvLow - ds.mvHigh) / dPh;   // мВ на pH, обычно < 0
  // Теоретическая крутизна тоже отрицательна в этой системе знаков.
  r.slopePct = measSlopeMv / (-theorMv) * 100.0f;
  r.polarityOk = (measSlopeMv < 0.0f) ? 1 : 0;

  // Смещение: где характеристика пересекает pH 7.
  r.offsetMv = ds.mvLow + measSlopeMv * (7.0f - DS_PH_LOW);
  if (!r.polarityOk) r.slopePct = -fabsf(r.slopePct);   // сигнал обратной полярности

  if (ds.haveMid) {
    float predMid = ds.mvLow + measSlopeMv * (DS_PH_MID - DS_PH_LOW);
    r.linearityMv = ds.mvMid - predMid;
  }
  if (ds.haveAlk) {
    float predAlk = ds.mvLow + measSlopeMv * (DS_PH_ALK - DS_PH_LOW);
    r.alkaliErrPh = (ds.mvAlk - predAlk) / measSlopeMv;
  }
  return r;
}

/** Текущее указание оператору. */
static void dsStatusText(char* out, size_t outLen) {
  if (ds.step == DS_IDLE) { snprintf(out, outLen, "прогон не запущен"); return; }
  if (ds.step == DS_DONE) { snprintf(out, outLen, "прогон завершён"); return; }
  snprintf(out, outLen, "[%u/%u] %s%s%s",
           (unsigned)ds.step, (unsigned)(DS_DONE - 1), DS_STEP_NAME[ds.step],
           ds.waitingConfirm ? " — " : " (идёт измерение)",
           ds.waitingConfirm ? ds.message : "");
}
