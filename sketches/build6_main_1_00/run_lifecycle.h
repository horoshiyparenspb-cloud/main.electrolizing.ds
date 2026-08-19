// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// run_lifecycle.h — ЖИЗНЕННЫЙ ЦИКЛ ОПЫТА И ДОПУСК К ОТЧЁТУ
// ----------------------------------------------------------------------------
// ЗАЧЕМ. Требование заказчика: полный отчёт выдаётся ТОЛЬКО после ввода
// данных титрования исходного и конечного растворов. Ввод можно отложить и
// внести позже через архив опытов.
//
// Смысл требования метрологический, а не организационный. Показания приборов
// без привязки к титрованию дают ±26 % по концентрации (см. МЕТОДЫ_И_НАБОРЫ),
// с привязкой — ±0.47 %. Отчёт, выпущенный до титрования, выглядел бы так же
// солидно, но содержал бы числа, отличающиеся в полсотни раз. Поэтому
// состояние «опыт закончен, но не подтверждён» вводится явно и живёт до
// момента ввода данных.
//
// *** ПОЧЕМУ СВЕРКА ИСХОДНОГО РАСТВОРА ВАЖНЕЕ КОНЕЧНОГО ***
// Исходный раствор готовится по навеске, его концентрация известна ДО опыта.
// Значит расхождение показаний с титрованием на старте — это чистая
// характеристика ПРИБОРА, без вклада процесса. Если приборы не сходятся уже
// здесь, продолжать бессмысленно: конечный результат будет так же неверен,
// но обнаружить это будет нечем.
//
// ТРИ ПРИЧИНЫ РАСХОЖДЕНИЯ, КОТОРЫЕ НАДО РАЗЛИЧАТЬ (tools/tolerance_calc.py):
//   * одинаковое смещение во всех точках -> сдвиг нуля, лечится калибровкой;
//   * расхождение растёт с концентрацией -> ошибка крутизны, нужна
//     двухточечная калибровка;
//   * расхождение случайно -> шум и монтаж, калибровка НЕ поможет.
// Без этого разделения совет «перекалибруйте» давался бы и там, где
// калибровка бесполезна, а оператор менял бы исправные электроды.
// ============================================================================
#pragma once

#define RUN_LIFECYCLE_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

// ---------------------------------------------------------------------------
// СОСТОЯНИЯ ОПЫТА
// ---------------------------------------------------------------------------
enum RunPhase : uint8_t {
  RUN_IDLE = 0,          // стенд свободен
  RUN_PREPARE,           // подготовка: сверка приборов с исходным титрованием
  RUN_READY,             // проверка пройдена, можно пускать
  RUN_ACTIVE,            // опыт идёт
  RUN_FINISHING,         // ток снят, ждём конечного титрования
  RUN_AWAIT_TITRATION,   // опыт закрыт, данных титрования нет — ОТЧЁТА НЕТ
  RUN_COMPLETE,          // данные введены, отчёт доступен
  RUN_VOID,              // опыт признан недействительным
  RUN_PHASE_COUNT
};

static const char* RUN_PHASE_NAME[RUN_PHASE_COUNT] = {
  "стенд свободен", "подготовка", "готов к пуску", "опыт идёт",
  "завершение", "ОЖИДАНИЕ ДАННЫХ ТИТРОВАНИЯ", "завершён, отчёт доступен",
  "признан недействительным"
};

// ---------------------------------------------------------------------------
// ДАННЫЕ ТИТРОВАНИЯ
// ---------------------------------------------------------------------------
struct TitrationPoint {
  uint32_t tSec;          // момент от начала опыта; 0 = исходный раствор
  float    concMolL;      // концентрация по титрованию
  float    aliquotL;      // объём изъятой аликвоты
  float    uncertPct;     // заявленная погрешность титрования, %
  // 40 байт: кириллица в UTF-8 по 2 байта на символ (см. run_archive.h)
  char     operatorName[40];
  uint8_t  valid;
};

#define RL_MAX_TITR 16

// Показания приборов в момент титрования — для сверки.
struct InstrumentSnapshot {
  float phValue;          // pH католита
  float ecMSm;            // УЭП
  float tempC;
  float ecConcMolL;       // концентрация, пересчитанная из УЭП
  uint8_t valid;
};

struct RunRecord {
  uint32_t runId;
  uint8_t  phase;
  float    volumeL;        // начальный объём католита
  float    chargeC;        // накопленный заряд
  uint32_t startUnix;
  uint32_t durationSec;

  TitrationPoint     titr[RL_MAX_TITR];
  InstrumentSnapshot snap[RL_MAX_TITR];
  uint8_t            titrCount;

  uint8_t hasInitial;      // есть титрование исходного раствора
  uint8_t hasFinal;        // есть титрование конечного раствора
};

static RunRecord run;

static void rlReset(uint32_t runId, float volumeL) {
  memset(&run, 0, sizeof(run));
  run.runId = runId;
  run.volumeL = volumeL;
  run.phase = RUN_IDLE;
}

// ---------------------------------------------------------------------------
// ДОПУСКИ СВЕРКИ
// ---------------------------------------------------------------------------
// Допуск = k=2 от совместной неопределённости двух исправных методов.
// Расчёт tools/tolerance_calc.py:
//   титрование (0.4 %) против УЭП (1.2 %) -> 2.53 %
// Округлено вверх до 3 % с запасом на неучтённое.
#define RL_TOL_EC_PCT      3.0f

// Для pH допуск задаётся в ЕДИНИЦАХ pH, а не процентах концентрации:
// метод логарифмический, и 52 % по концентрации (что дал бы прямой расчёт)
// не имеет практического смысла. Величина берётся из профиля канала.
#define RL_TOL_PH_DEFAULT  0.15f

/** Ожидаемый pH сильного основания по концентрации из титрования.
 *  gamma — коэффициент активности; при 0.5 М принят 0.68, справочные
 *  данные расходятся на 5-10 %, что даёт ~0.04 pH и учтено в допуске. */
static float rlExpectedPh(float concMolL, float gamma) {
  if (!isfinite(concMolL) || concMolL <= 0.0f) return NAN;
  if (!isfinite(gamma) || gamma <= 0.0f) gamma = 0.68f;
  return 14.0f + log10f(concMolL * gamma);
}

// ---------------------------------------------------------------------------
// ХАРАКТЕР РАСХОЖДЕНИЯ
// ---------------------------------------------------------------------------
enum MismatchKind : uint8_t {
  MM_NONE = 0,       // в пределах допуска
  MM_OFFSET,         // постоянное смещение — лечится калибровкой
  MM_SLOPE,          // ошибка крутизны — нужна двухточечная калибровка
  MM_SCATTER,        // случайный разброс — монтаж, калибровка не поможет
  MM_INSUFFICIENT,   // мало точек для суждения
};

static const char* MM_KIND_NAME[] = {
  "сходится", "постоянное смещение", "ошибка крутизны",
  "случайный разброс", "недостаточно точек"
};

struct MismatchReport {
  uint8_t kind;
  float   meanDev;     // среднее отклонение
  float   spread;      // разброс отклонений
  float   trend;       // наклон зависимости отклонения от концентрации
  char    advice[224];   // 160 обрезало текст посреди UTF-8
};

/**
 * Классификация расхождения показаний pH с ожиданием по титрованию.
 *
 * Различаются три случая по форме зависимости отклонения от концентрации:
 *   постоянное  -> смещение нуля, двухточечная калибровка исправит;
 *   растущее    -> ошибка крутизны, тоже калибровка, но обязательно по двум
 *                  точкам, охватывающим рабочий диапазон;
 *   случайное   -> калибровка бесполезна, дефект в монтаже.
 *
 * Порог разделения: если разброс сопоставим со средним отклонением, это
 * шум; если разброс мал, а среднее велико — систематика.
 */
static MismatchReport rlClassifyMismatch(const float* dev, uint8_t n,
                                         const float* conc, float tolerance) {
  MismatchReport r; memset(&r, 0, sizeof(r));
  r.meanDev = r.spread = r.trend = NAN;

  if (!dev || n < 2) {
    r.kind = MM_INSUFFICIENT;
    snprintf(r.advice, sizeof(r.advice),
             "нужно не менее двух точек сверки; проведите титрование "
             "исходного раствора и хотя бы одной контрольной точки");
    return r;
  }

  float sum = 0.0f;
  for (uint8_t i = 0; i < n; i++) sum += dev[i];
  r.meanDev = sum / n;

  float ss = 0.0f;
  for (uint8_t i = 0; i < n; i++) { float d = dev[i] - r.meanDev; ss += d*d; }
  r.spread = (n > 1) ? sqrtf(ss / (n - 1)) : 0.0f;

  // наклон отклонения по концентрации (метод наименьших квадратов)
  if (conc && n >= 3) {
    float mc = 0.0f;
    for (uint8_t i = 0; i < n; i++) mc += conc[i];
    mc /= n;
    float num = 0.0f, den = 0.0f;
    for (uint8_t i = 0; i < n; i++) {
      float dc = conc[i] - mc;
      num += dc * (dev[i] - r.meanDev);
      den += dc * dc;
    }
    r.trend = (den > 1e-12f) ? num / den : 0.0f;
  }

  if (fabsf(r.meanDev) <= tolerance && r.spread <= tolerance) {
    r.kind = MM_NONE;
    snprintf(r.advice, sizeof(r.advice),
             "расхождение %.3f в пределах допуска %.3f — приборы исправны",
             (double)r.meanDev, (double)tolerance);
    return r;
  }

  // Случайный разброс: колебания больше самого смещения.
  if (r.spread > fabsf(r.meanDev)) {
    r.kind = MM_SCATTER;
    snprintf(r.advice, sizeof(r.advice),
             "разброс %.3f превышает смещение %.3f: КАЛИБРОВКА НЕ ПОМОЖЕТ. "
             "Проверьте экран, утечку монтажа и контакт электрода",
             (double)r.spread, (double)fabsf(r.meanDev));
    return r;
  }

  // Систематика: смещение или крутизна.
  if (isfinite(r.trend) && conc && n >= 3) {
    float spanEffect = 0.0f;
    float cmin = conc[0], cmax = conc[0];
    for (uint8_t i = 1; i < n; i++) {
      if (conc[i] < cmin) cmin = conc[i];
      if (conc[i] > cmax) cmax = conc[i];
    }
    spanEffect = fabsf(r.trend) * (cmax - cmin);
    if (spanEffect > fabsf(r.meanDev) * 0.5f) {
      r.kind = MM_SLOPE;
      snprintf(r.advice, sizeof(r.advice),
               "отклонение растёт с концентрацией (%.3f на диапазон): ошибка "
               "крутизны. Калибровка ПО ДВУМ точкам, охватывающим рабочий диапазон",
               (double)spanEffect);
      return r;
    }
  }

  r.kind = MM_OFFSET;
  snprintf(r.advice, sizeof(r.advice),
           "постоянное смещение %.3f при допуске %.3f: перекалибруйте электрод "
           "по буферам, смещение снимется",
           (double)r.meanDev, (double)tolerance);
  return r;
}

// ---------------------------------------------------------------------------
// ПОДГОТОВКА ОПЫТА
// ---------------------------------------------------------------------------
enum PrepVerdict : uint8_t {
  PREP_OK = 0,
  PREP_NEED_TITRATION,   // не введено титрование исходного раствора
  PREP_MISMATCH,         // приборы не сходятся с титрованием
  PREP_DENY,             // прочие причины (нет каналов, блокировки)
};

static const char* PREP_VERDICT_NAME[] = {
  "готов к пуску", "нужно титрование исходного раствора",
  "приборы расходятся с титрованием", "пуск запрещён"
};

struct PrepResult {
  uint8_t verdict;
  float   phDev;         // отклонение pH от ожидания
  float   ecDevPct;      // отклонение УЭП от ожидания, %
  uint8_t mismatchKind;
  char    reason[192];
};

/** Внесение точки титрования. tSec = 0 означает исходный раствор. */
static bool rlAddTitration(uint32_t tSec, float concMolL, float aliquotL,
                           float uncertPct, const char* op,
                           const InstrumentSnapshot* snap) {
  if (run.titrCount >= RL_MAX_TITR) return false;
  if (!isfinite(concMolL) || concMolL < 0.0f || concMolL > 20.0f) return false;
  if (!isfinite(aliquotL) || aliquotL < 0.0f) return false;
  TitrationPoint& t = run.titr[run.titrCount];
  t.tSec = tSec;
  t.concMolL = concMolL;
  t.aliquotL = aliquotL;
  t.uncertPct = (isfinite(uncertPct) && uncertPct > 0.0f) ? uncertPct : 0.4f;
  snprintf(t.operatorName, sizeof(t.operatorName), "%s", op ? op : "");
  t.valid = 1;
  if (snap) run.snap[run.titrCount] = *snap;
  run.titrCount++;
  if (tSec == 0) run.hasInitial = 1;
  return true;
}

/** Отметка о титровании конечного раствора. */
static bool rlSetFinalTitration(float concMolL, float uncertPct, const char* op,
                                const InstrumentSnapshot* snap) {
  if (!rlAddTitration(run.durationSec ? run.durationSec : 0xFFFFFFFEu,
                      concMolL, 0.0f, uncertPct, op, snap)) return false;
  run.hasFinal = 1;
  return true;
}

/**
 * Проверка готовности к пуску.
 *
 * Ключевое: сверка показаний с титрованием ИСХОДНОГО раствора. Его
 * концентрация известна независимо, поэтому расхождение здесь — чистая
 * характеристика приборов, без вклада процесса.
 */
static PrepResult rlCheckPrepare(float phTolerance, float gamma) {
  PrepResult r; memset(&r, 0, sizeof(r));
  r.phDev = r.ecDevPct = NAN;
  r.mismatchKind = MM_INSUFFICIENT;

  if (!run.hasInitial) {
    r.verdict = PREP_NEED_TITRATION;
    snprintf(r.reason, sizeof(r.reason),
             "введите титрование исходного раствора: без него расхождение "
             "приборов невозможно отличить от хода процесса");
    return r;
  }

  // ищем исходную точку
  int8_t idx = -1;
  for (uint8_t i = 0; i < run.titrCount; i++)
    if (run.titr[i].valid && run.titr[i].tSec == 0) { idx = (int8_t)i; break; }
  if (idx < 0 || !run.snap[idx].valid) {
    r.verdict = PREP_NEED_TITRATION;
    snprintf(r.reason, sizeof(r.reason),
             "нет показаний приборов в момент исходного титрования");
    return r;
  }

  const TitrationPoint& T = run.titr[idx];
  const InstrumentSnapshot& S = run.snap[idx];
  if (!(phTolerance > 0.0f)) phTolerance = RL_TOL_PH_DEFAULT;

  float phExp = rlExpectedPh(T.concMolL, gamma);
  if (isfinite(phExp) && isfinite(S.phValue)) r.phDev = S.phValue - phExp;

  if (isfinite(S.ecConcMolL) && T.concMolL > 0.0f)
    r.ecDevPct = (S.ecConcMolL - T.concMolL) / T.concMolL * 100.0f;

  bool phBad = isfinite(r.phDev) && fabsf(r.phDev) > phTolerance;
  bool ecBad = isfinite(r.ecDevPct) && fabsf(r.ecDevPct) > RL_TOL_EC_PCT;

  if (phBad || ecBad) {
    r.verdict = PREP_MISMATCH;
    // По одной точке характер расхождения определить нельзя — сообщаем
    // об этом честно, а не выдаём догадку за диагноз.
    r.mismatchKind = MM_INSUFFICIENT;
    snprintf(r.reason, sizeof(r.reason),
             "%s%s%s; по одной точке причину не установить — проведите "
             "диагностический прогон",
             phBad ? "pH расходится на " : "",
             phBad ? "" : "",
             ecBad ? "УЭП вне допуска" : "");
    if (phBad)
      snprintf(r.reason, sizeof(r.reason),
               "pH расходится с титрованием на %.3f при допуске %.3f%s; "
               "по одной точке причину не установить — нужен диагностический прогон",
               (double)r.phDev, (double)phTolerance,
               ecBad ? ", УЭП тоже вне допуска" : "");
    else
      snprintf(r.reason, sizeof(r.reason),
               "УЭП расходится с титрованием на %.1f %% при допуске %.1f %%",
               (double)r.ecDevPct, (double)RL_TOL_EC_PCT);
    return r;
  }

  r.verdict = PREP_OK;
  r.mismatchKind = MM_NONE;
  snprintf(r.reason, sizeof(r.reason),
           "приборы сходятся: pH %+.3f (допуск %.3f), УЭП %+.1f %% (допуск %.1f %%)",
           (double)(isfinite(r.phDev) ? r.phDev : 0.0f), (double)phTolerance,
           (double)(isfinite(r.ecDevPct) ? r.ecDevPct : 0.0f), (double)RL_TOL_EC_PCT);
  return r;
}

// ---------------------------------------------------------------------------
// ДОПУСК К ОТЧЁТУ
// ---------------------------------------------------------------------------
enum ReportVerdict : uint8_t {
  REP_READY = 0,           // полный отчёт доступен
  REP_NEED_INITIAL,        // нет исходного титрования
  REP_NEED_FINAL,          // нет конечного титрования
  REP_NOT_FINISHED,        // опыт ещё идёт
  REP_VOID,                // опыт недействителен
};

static const char* REP_VERDICT_NAME[] = {
  "полный отчёт доступен", "нет титрования исходного раствора",
  "нет титрования конечного раствора", "опыт не завершён",
  "опыт признан недействительным"
};

/**
 * Можно ли выпускать полный отчёт.
 *
 * Требование заказчика: только после ввода титрования исходного И конечного
 * растворов. Промежуточный отчёт (без коррекции) допустим, но помечается
 * как предварительный — это разные документы.
 */
static uint8_t rlReportAllowed(char* why, size_t wn) {
  if (run.phase == RUN_VOID) {
    if (why) snprintf(why, wn, "опыт признан недействительным");
    return REP_VOID;
  }
  if (run.phase == RUN_ACTIVE || run.phase == RUN_PREPARE ||
      run.phase == RUN_READY  || run.phase == RUN_IDLE) {
    if (why) snprintf(why, wn, "опыт не завершён (%s)", RUN_PHASE_NAME[run.phase]);
    return REP_NOT_FINISHED;
  }
  if (!run.hasInitial) {
    if (why) snprintf(why, wn,
      "введите титрование исходного раствора — можно позже через архив опытов");
    return REP_NEED_INITIAL;
  }
  if (!run.hasFinal) {
    if (why) snprintf(why, wn,
      "введите титрование конечного раствора — можно позже через архив опытов");
    return REP_NEED_FINAL;
  }
  if (why) snprintf(why, wn, "данные титрования полные, отчёт можно выпускать");
  return REP_READY;
}

/** Переход опыта в состояние ожидания титрования после снятия тока. */
static void rlFinishRun(uint32_t durationSec) {
  run.durationSec = durationSec;
  run.phase = (run.hasInitial && run.hasFinal) ? RUN_COMPLETE : RUN_AWAIT_TITRATION;
}

/** Довнесение данных через архив: опыт может закрыться задним числом. */
static bool rlCompleteFromArchive() {
  if (run.phase != RUN_AWAIT_TITRATION) return false;
  if (!run.hasInitial || !run.hasFinal) return false;
  run.phase = RUN_COMPLETE;
  return true;
}
