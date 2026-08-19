// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// diagnostics.h — ДИАГНОСТИЧЕСКИЙ ПРОГОН УСИЛИТЕЛЕЙ, ЭЛЕКТРОДОВ И МЕТОДИК
// ----------------------------------------------------------------------------
// ЗАЧЕМ. Через установку прогоняется раствор ЗАВЕДОМО ИЗВЕСТНОГО состава.
// Всё, что приборы показывают сверх ожидаемого, — их собственная ошибка.
// Задача модуля: измерить её, отличить допустимую от недопустимой и назвать
// причину так, чтобы оператор знал, что делать.
//
// *** ГЛАВНОЕ ТРЕБОВАНИЕ: ОТДЕЛИТЬ ЭЛЕКТРОД ОТ ТРАКТА ***
// Без этого разделения диагностика вредна: оператор будет менять исправные
// электроды, а неисправность останется в монтаже. Признаки различаются:
//
//   ЭЛЕКТРОД: смещение нуля, падение крутизны, замедление отклика, дрейф.
//             Всё это МЕДЛЕННЫЕ и ВОСПРОИЗВОДИМЫЕ явления.
//   ТРАКТ:    шум, случайный разброс, скачки, зависимость от прикосновения.
//             Всё это БЫСТРЫЕ и НЕВОСПРОИЗВОДИМЫЕ явления.
//
// Поэтому шум измеряется отдельно от смещения, и вердикт по нему выносится
// раньше: если тракт шумит, судить об электроде нельзя.
//
// ПОРОГИ ВЫЧИСЛЕНЫ, А НЕ НАЗНАЧЕНЫ (tools/tolerance_calc.py):
//   допустимый дрейф = такой, при котором его вклад не превышает суммы
//   прочих статей бюджета. Для pH это 7 мВ/сут.
//   Справочная норма исправного электрода 1..3 мВ/сут, поэтому введены
//   ДВА порога: 3 мВ/сут — предупреждение (начало деградации),
//   7 мВ/сут — отказ (дрейф стал главной статьёй бюджета).
// ============================================================================
#pragma once

#define DIAGNOSTICS_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#define DG_NERNST_25C     0.059159f

// --- Пороги для pH-электрода ---
#define DG_OFFSET_WARN_MV   20.0f    // смещение нуля: норма для рабочего
#define DG_OFFSET_FAIL_MV   50.0f    // выше — электрод изношен
#define DG_SLOPE_WARN_PCT   95.0f    // крутизна ниже — требует внимания
#define DG_SLOPE_FAIL_PCT   92.0f    // ниже — мембрана деградировала
#define DG_SLOPE_MAX_PCT   102.0f    // выше 102 % физически невозможно
#define DG_T90_WARN_S       30.0f    // время отклика
#define DG_T90_FAIL_S       60.0f
#define DG_DRIFT_WARN_MVD    3.0f    // мВ/сут: граница справочной нормы
#define DG_DRIFT_FAIL_MVD    7.0f    // мВ/сут: дрейф стал главной статьёй
#define DG_NOISE_FAIL_MV     1.0f    // шум при неподвижном растворе

// --- Пороги для канала EC ---
#define DG_EC_K_DEV_PCT      2.0f    // уход константы ячейки
#define DG_EC_LIN_PCT        3.0f    // нелинейность по двум стандартам
#define DG_EC_DRIFT_PCT_D    5.0f    // дрейф ячейки, %/сут

enum DiagVerdict : uint8_t {
  DG_OK = 0,
  DG_WARN,
  DG_FAIL,
  DG_UNKNOWN,
};

static const char* DG_VERDICT_NAME[] = { "исправен", "внимание", "неисправен", "не проверен" };

// Что именно неисправно — определяет действие оператора.
enum DiagFault : uint8_t {
  DF_NONE = 0,
  DF_TRACT_NOISE,      // шум тракта: экран, утечка, контакт
  DF_ELECTRODE_OFFSET, // смещение нуля: калибровка
  DF_ELECTRODE_SLOPE,  // крутизна: замена электрода
  DF_ELECTRODE_SLOW,   // отклик: чистка мембраны
  DF_ELECTRODE_DRIFT,  // дрейф: герметичность, электролит
  DF_CELL_CONSTANT,    // EC: константа ячейки уплыла
  DF_CELL_LINEARITY,   // EC: нелинейность
  DF_NO_DATA,
};

static const char* DF_FAULT_NAME[] = {
  "нет", "шум измерительного тракта", "смещение нуля электрода",
  "падение крутизны электрода", "замедленный отклик электрода",
  "дрейф электрода", "уход константы ячейки", "нелинейность канала EC",
  "нет данных"
};

// ---------------------------------------------------------------------------
// РЕЗУЛЬТАТ ПРОГОНА pH
// ---------------------------------------------------------------------------
struct PhDiagResult {
  float   offsetMv;      // смещение в точке pH 7
  float   slopePct;      // крутизна в процентах от теоретической
  float   t90Sec;        // время отклика
  float   driftMvPerDay;
  float   noiseMv;       // СКО при неподвижном растворе
  float   alkaliErr;     // ошибка в щелочной точке (0.01 M NaOH)
  uint8_t verdict;
  uint8_t fault;
  char    note[224];
};

/**
 * Разбор диагностического прогона pH-канала.
 *
 * Порядок проверок отражает причинно-следственную связь, а не важность:
 * сначала тракт, потом электрод. Если тракт шумит, измеренные смещение и
 * крутизна недостоверны, и судить об электроде нельзя — это была бы
 * диагностика по испорченным данным.
 */
static PhDiagResult dgAnalyzePh(float offsetMv, float slopePct, float t90Sec,
                                float driftMvPerDay, float noiseMv, float alkaliErr) {
  PhDiagResult r; memset(&r, 0, sizeof(r));
  r.offsetMv = offsetMv; r.slopePct = slopePct; r.t90Sec = t90Sec;
  r.driftMvPerDay = driftMvPerDay; r.noiseMv = noiseMv; r.alkaliErr = alkaliErr;

  if (!isfinite(offsetMv) || !isfinite(slopePct)) {
    r.verdict = DG_UNKNOWN; r.fault = DF_NO_DATA;
    snprintf(r.note, sizeof(r.note), "прогон не выполнен или данные неполны");
    return r;
  }

  // 1. ТРАКТ — первым. Шум обесценивает все прочие измерения.
  if (isfinite(noiseMv) && noiseMv > DG_NOISE_FAIL_MV) {
    r.verdict = DG_FAIL; r.fault = DF_TRACT_NOISE;
    snprintf(r.note, sizeof(r.note),
             "шум %.2f мВ при неподвижном растворе (норма < %.1f): дефект НЕ в "
             "электроде. Проверьте экран кабеля, утечку монтажа, контакт BNC, "
             "изоляцию земель коробок (> 1 МОм). Смещение и крутизна при таком "
             "шуме недостоверны",
             (double)noiseMv, (double)DG_NOISE_FAIL_MV);
    return r;
  }

  // 2. Крутизна — самый тяжёлый дефект электрода: калибровкой не лечится.
  if (slopePct > DG_SLOPE_MAX_PCT) {
    r.verdict = DG_FAIL; r.fault = DF_CELL_LINEARITY;
    snprintf(r.note, sizeof(r.note),
             "крутизна %.1f %% выше физического предела: ошибка в буферах либо "
             "перепутаны значения при калибровке", (double)slopePct);
    return r;
  }
  if (slopePct < DG_SLOPE_FAIL_PCT) {
    r.verdict = DG_FAIL; r.fault = DF_ELECTRODE_SLOPE;
    snprintf(r.note, sizeof(r.note),
             "крутизна %.1f %% ниже предела %.0f %%: мембрана деградировала. "
             "КАЛИБРОВКА НЕ ПОМОЖЕТ — требуется замена электрода",
             (double)slopePct, (double)DG_SLOPE_FAIL_PCT);
    return r;
  }

  // 3. Дрейф — определяет, надолго ли хватит калибровки.
  if (isfinite(driftMvPerDay) && driftMvPerDay > DG_DRIFT_FAIL_MVD) {
    r.verdict = DG_FAIL; r.fault = DF_ELECTRODE_DRIFT;
    snprintf(r.note, sizeof(r.note),
             "дрейф %.1f мВ/сут при пределе %.0f: нарушена герметичность или "
             "истощён электролит. Дрейф стал главной статьёй бюджета — "
             "результаты недостоверны между калибровками",
             (double)driftMvPerDay, (double)DG_DRIFT_FAIL_MVD);
    return r;
  }

  // 4. Смещение — лечится калибровкой, но большое означает износ.
  if (fabsf(offsetMv) > DG_OFFSET_FAIL_MV) {
    r.verdict = DG_FAIL; r.fault = DF_ELECTRODE_OFFSET;
    snprintf(r.note, sizeof(r.note),
             "смещение %.1f мВ выше предела %.0f: электрод на исходе ресурса. "
             "Калибровка снимет смещение, но ресурс близок к концу",
             (double)offsetMv, (double)DG_OFFSET_FAIL_MV);
    return r;
  }

  // 5. Отклик — часто первый признак загрязнения.
  if (isfinite(t90Sec) && t90Sec > DG_T90_FAIL_S) {
    r.verdict = DG_FAIL; r.fault = DF_ELECTRODE_SLOW;
    snprintf(r.note, sizeof(r.note),
             "отклик %.0f с при пределе %.0f: загрязнение мембраны. Промыть "
             "0.1 М HCl, затем выдержать в 3 М KCl не менее 2 ч",
             (double)t90Sec, (double)DG_T90_FAIL_S);
    return r;
  }

  // --- предупреждения ---
  if (slopePct < DG_SLOPE_WARN_PCT) {
    r.verdict = DG_WARN; r.fault = DF_ELECTRODE_SLOPE;
    snprintf(r.note, sizeof(r.note),
             "крутизна %.1f %% (норма > %.0f): электрод стареет. Калибровать "
             "перед каждой серией, планировать замену",
             (double)slopePct, (double)DG_SLOPE_WARN_PCT);
    return r;
  }
  if (isfinite(driftMvPerDay) && driftMvPerDay > DG_DRIFT_WARN_MVD) {
    r.verdict = DG_WARN; r.fault = DF_ELECTRODE_DRIFT;
    snprintf(r.note, sizeof(r.note),
             "дрейф %.1f мВ/сут выше нормы %.0f: сократите интервал между "
             "калибровками либо замените электрод",
             (double)driftMvPerDay, (double)DG_DRIFT_WARN_MVD);
    return r;
  }
  if (fabsf(offsetMv) > DG_OFFSET_WARN_MV) {
    r.verdict = DG_WARN; r.fault = DF_ELECTRODE_OFFSET;
    snprintf(r.note, sizeof(r.note),
             "смещение %.1f мВ выше нормы %.0f: калибровать перед каждой серией",
             (double)offsetMv, (double)DG_OFFSET_WARN_MV);
    return r;
  }
  if (isfinite(t90Sec) && t90Sec > DG_T90_WARN_S) {
    r.verdict = DG_WARN; r.fault = DF_ELECTRODE_SLOW;
    snprintf(r.note, sizeof(r.note),
             "отклик %.0f с (норма < %.0f): начинается загрязнение мембраны",
             (double)t90Sec, (double)DG_T90_WARN_S);
    return r;
  }

  r.verdict = DG_OK; r.fault = DF_NONE;
  snprintf(r.note, sizeof(r.note),
           "смещение %.1f мВ, крутизна %.1f %%, отклик %.0f с, дрейф %.1f мВ/сут "
           "— всё в норме",
           (double)offsetMv, (double)slopePct,
           (double)(isfinite(t90Sec) ? t90Sec : 0.0f),
           (double)(isfinite(driftMvPerDay) ? driftMvPerDay : 0.0f));
  return r;
}

// ---------------------------------------------------------------------------
// РЕЗУЛЬТАТ ПРОГОНА EC
// ---------------------------------------------------------------------------
struct EcDiagResult {
  float   kMeasured;     // измеренная константа ячейки
  float   kNominal;
  float   kDevPct;
  float   linErrPct;     // нелинейность по двум стандартам
  float   driftPctPerDay;
  uint8_t verdict;
  uint8_t fault;
  char    note[224];
};

/**
 * Разбор прогона канала EC по двум стандартам KCl.
 *
 * Два стандарта нужны обязательно: по одному нельзя отличить уход константы
 * (сдвиг) от нелинейности (изменение формы). Для нашего диапазона это
 * 0.1 M KCl (12.88 мСм/см) и 1.0 M KCl (111.8 мСм/см) — последний
 * попадает в область католита.
 */
static EcDiagResult dgAnalyzeEc(float sigmaLowRef, float sigmaLowMeas,
                                float sigmaHighRef, float sigmaHighMeas,
                                float kNominal, float driftPctPerDay) {
  EcDiagResult r; memset(&r, 0, sizeof(r));
  r.kMeasured = r.kDevPct = r.linErrPct = NAN;
  r.kNominal = kNominal;
  r.driftPctPerDay = driftPctPerDay;

  if (!isfinite(sigmaLowRef) || !isfinite(sigmaLowMeas) ||
      !(sigmaLowRef > 0.0f) || !(sigmaLowMeas > 0.0f)) {
    r.verdict = DG_UNKNOWN; r.fault = DF_NO_DATA;
    snprintf(r.note, sizeof(r.note), "нет данных по нижнему стандарту");
    return r;
  }

  // Константа ячейки определяется по нижнему стандарту.
  float kLow = kNominal * sigmaLowRef / sigmaLowMeas;
  r.kMeasured = kLow;
  r.kDevPct = (kLow - kNominal) / kNominal * 100.0f;

  // Нелинейность: отношение измеренного к эталонному должно быть одинаковым
  // на обоих стандартах. Расхождение и есть нелинейность.
  if (isfinite(sigmaHighRef) && isfinite(sigmaHighMeas) &&
      sigmaHighRef > 0.0f && sigmaHighMeas > 0.0f) {
    float ratioLow  = sigmaLowMeas / sigmaLowRef;
    float ratioHigh = sigmaHighMeas / sigmaHighRef;
    r.linErrPct = (ratioHigh - ratioLow) / ratioLow * 100.0f;
  }

  if (isfinite(r.linErrPct) && fabsf(r.linErrPct) > DG_EC_LIN_PCT) {
    r.verdict = DG_FAIL; r.fault = DF_CELL_LINEARITY;
    snprintf(r.note, sizeof(r.note),
             "нелинейность %.1f %% при пределе %.0f: вероятна поляризация "
             "электродов на верхнем стандарте. Поднимите частоту возбуждения "
             "или увеличьте площадь электродов",
             (double)r.linErrPct, (double)DG_EC_LIN_PCT);
    return r;
  }
  if (isfinite(driftPctPerDay) && driftPctPerDay > DG_EC_DRIFT_PCT_D) {
    r.verdict = DG_FAIL; r.fault = DF_CELL_CONSTANT;
    snprintf(r.note, sizeof(r.note),
             "дрейф ячейки %.1f %%/сут при пределе %.0f: электроды зарастают "
             "или пассивируются. Зачистить, для 316L в анолите — заменить на графит",
             (double)driftPctPerDay, (double)DG_EC_DRIFT_PCT_D);
    return r;
  }
  if (fabsf(r.kDevPct) > DG_EC_K_DEV_PCT) {
    r.verdict = DG_WARN; r.fault = DF_CELL_CONSTANT;
    snprintf(r.note, sizeof(r.note),
             "константа ячейки ушла на %.1f %% (%.2f против %.2f): внесите "
             "новое значение либо зачистите электроды",
             (double)r.kDevPct, (double)r.kMeasured, (double)kNominal);
    return r;
  }

  r.verdict = DG_OK; r.fault = DF_NONE;
  snprintf(r.note, sizeof(r.note),
           "константа %.2f (уход %.1f %%), нелинейность %.1f %% — канал исправен",
           (double)r.kMeasured, (double)r.kDevPct,
           (double)(isfinite(r.linErrPct) ? r.linErrPct : 0.0f));
  return r;
}

// ---------------------------------------------------------------------------
// СВОДНОЕ ЗАКЛЮЧЕНИЕ ПО ПРОГОНУ
// ---------------------------------------------------------------------------
struct DiagSummary {
  uint8_t worstVerdict;
  uint8_t channelsOk;
  uint8_t channelsWarn;
  uint8_t channelsFail;
  char    conclusion[256];
};

/** Сводка: что делать оператору по итогам прогона всех каналов. */
static DiagSummary dgSummarize(const uint8_t* verdicts, const uint8_t* faults,
                               uint8_t n) {
  DiagSummary s; memset(&s, 0, sizeof(s));
  s.worstVerdict = DG_OK;
  bool tractIssue = false;

  for (uint8_t i = 0; i < n; i++) {
    switch (verdicts[i]) {
      case DG_OK:   s.channelsOk++;   break;
      case DG_WARN: s.channelsWarn++; if (s.worstVerdict < DG_WARN) s.worstVerdict = DG_WARN; break;
      case DG_FAIL: s.channelsFail++; s.worstVerdict = DG_FAIL; break;
      default: break;
    }
    if (faults && faults[i] == DF_TRACT_NOISE) tractIssue = true;
  }

  // Шум тракта выносится в заключение отдельно: он объясняет отказы сразу
  // нескольких каналов одной причиной, и чинить надо её, а не электроды.
  if (tractIssue) {
    snprintf(s.conclusion, sizeof(s.conclusion),
             "ОБНАРУЖЕН ШУМ ТРАКТА. Прежде чем трогать электроды, устраните "
             "его: экранирование, утечка монтажа, изоляция земель. Прочие "
             "измерения при шумящем тракте недостоверны. Каналов: %u норма, "
             "%u внимание, %u отказ",
             s.channelsOk, s.channelsWarn, s.channelsFail);
    return s;
  }
  if (s.channelsFail > 0) {
    snprintf(s.conclusion, sizeof(s.conclusion),
             "%u канал(ов) неисправны, работа на них запрещена. %u требуют "
             "внимания, %u в норме", s.channelsFail, s.channelsWarn, s.channelsOk);
    return s;
  }
  if (s.channelsWarn > 0) {
    snprintf(s.conclusion, sizeof(s.conclusion),
             "все каналы работоспособны, но %u требуют учащённой калибровки; "
             "%u в норме", s.channelsWarn, s.channelsOk);
    return s;
  }
  snprintf(s.conclusion, sizeof(s.conclusion),
           "все %u каналов в норме, установка готова к работе", s.channelsOk);
  return s;
}
