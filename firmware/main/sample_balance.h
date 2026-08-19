// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// sample_balance.h — ЖУРНАЛ ОТБОРА ПРОБ И МАТЕРИАЛЬНЫЙ БАЛАНС
// ----------------------------------------------------------------------------
// ЗАЧЕМ ПОЯВИЛСЯ. Заказчик сообщил, что титрование доступно бесплатно и
// возможны контрольные точки ПО ХОДУ опыта, а не только до и после. Это
// снимает главное метрологическое ограничение: концентрацию теперь даёт
// титрование (±0.4 %), а не потенциометрия (±26 %).
//
// Но появляется физическое обстоятельство, которого раньше не было:
// КАЖДАЯ ПРОБА ИЗЫМАЕТ ВЕЩЕСТВО ИЗ СИСТЕМЫ. Без учёта это систематическая
// ошибка в одну сторону — выход по току занижается.
//
// Численное моделирование (tools/sampling_balance.py, интегрирование по
// секундам при истинном выходе 90 %):
//
//   аликвота  проб   выход с учётом   выход без учёта
//     5 мл      5        90.00 %          87.72 %
//    10 мл      9        90.00 %          81.42 %
//
// С учётом изъятого метод точен при любом числе проб. Без учёта ошибка
// растёт и достигает 9 %.
//
// *** ДВЕ ОШИБКИ, НАЙДЕННЫЕ ПРИ ПРОВЕРКЕ СОБСТВЕННОГО РАСЧЁТА ***
//
// 1) Я смешал объём ПРОБЫ и объём ТИТРАНТА. 25 мл — это типичный расход
//    титранта из бюретки, а изымается из системы аликвота 2..5 мл.
//    Прежняя оценка возмущения была завышена в 5..10 раз.
//
// 2) Формула «ошибка = доля изъятого объёма» оказалась завышающей вдвое:
//    реальная ошибка меньше, потому что ранние пробы содержат мало
//    вещества. Годится как оценка сверху, но не как поправка.
//
// Отсюда требование: баланс считается ЧЕСТНО по журналу отборов, а не
// приближённой формулой.
// ============================================================================
#pragma once

#define SAMPLE_BALANCE_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#define SB_FARADAY        96485.33f   // Кл/моль
#define SB_MAX_SAMPLES    16
// Предел изъятия, при котором опыт признаётся недостоверным. При потере
// более 15 % объёма меняется плотность тока на единицу объёма, и сравнивать
// такой опыт с другими некорректно — это не погрешность, а другие условия.
#define SB_MAX_REMOVED_FRAC 0.15f

// Одна проба. Момент, объём аликвоты и результат титрования.
struct SampleRecord {
  uint32_t tSec;         // момент отбора от начала опыта, с
  float    aliquotL;     // объём изъятой аликвоты, л
  float    concMolL;     // концентрация по титрованию, моль/л
  float    ecMSm;        // УЭП в этот момент (для привязки кривой)
  uint8_t  valid;
};

struct SampleBalance {
  SampleRecord rec[SB_MAX_SAMPLES];
  uint8_t  count;
  float    v0L;          // начальный объём, л
  float    chargeC;      // накопленный заряд, Кл
  uint32_t runSec;       // длительность опыта, с
};

static SampleBalance sb;

static void sbReset(float v0L) {
  memset(&sb, 0, sizeof(sb));
  sb.v0L = (isfinite(v0L) && v0L > 0.0f) ? v0L : NAN;
}

/** Текущий объём с учётом всех предыдущих отборов.
 *  Объём НЕ константа: каждая проба его уменьшает. Именно это упускается
 *  при наивном расчёте n = c_кон * V0. */
static float sbVolumeAt(uint32_t tSec) {
  if (!isfinite(sb.v0L)) return NAN;
  float v = sb.v0L;
  for (uint8_t i = 0; i < sb.count; i++)
    if (sb.rec[i].valid && sb.rec[i].tSec <= tSec) v -= sb.rec[i].aliquotL;
  return v;
}

static float sbVolumeNow() { return sbVolumeAt(0xFFFFFFFFu); }

/** Суммарно изъято вещества, моль. */
static float sbRemovedMol() {
  float n = 0.0f;
  for (uint8_t i = 0; i < sb.count; i++)
    if (sb.rec[i].valid) n += sb.rec[i].concMolL * sb.rec[i].aliquotL;
  return n;
}

/** Доля изъятого объёма от начального. */
static float sbRemovedFrac() {
  if (!isfinite(sb.v0L) || sb.v0L <= 0.0f) return NAN;
  float v = 0.0f;
  for (uint8_t i = 0; i < sb.count; i++)
    if (sb.rec[i].valid) v += sb.rec[i].aliquotL;
  return v / sb.v0L;
}

/**
 * Регистрация отбора пробы.
 * Отвергает физически невозможные данные: отрицательные объёмы,
 * концентрацию вне разумного диапазона, отбор больше остатка.
 */
static bool sbAddSample(uint32_t tSec, float aliquotL, float concMolL, float ecMSm) {
  if (sb.count >= SB_MAX_SAMPLES) return false;
  if (!isfinite(aliquotL) || aliquotL <= 0.0f) return false;
  if (!isfinite(concMolL) || concMolL < 0.0f || concMolL > 20.0f) return false;
  float left = sbVolumeNow();
  if (!isfinite(left) || aliquotL >= left) return false;   // нельзя изъять больше, чем есть
  SampleRecord& r = sb.rec[sb.count++];
  r.tSec = tSec;
  r.aliquotL = aliquotL;
  r.concMolL = concMolL;
  r.ecMSm = ecMSm;
  r.valid = 1;
  return true;
}

/**
 * Выход по току.
 *
 * eta = z*F*n_всего / (I*t), где n_всего — накопленное вещество, включая
 * то, что унесено пробами.
 *
 *   n_всего = c_конечная * V_остаток + сумма(c_i * V_аликвоты_i)
 *
 * Второе слагаемое и есть поправка. Без него выход занижается на 2..9 %
 * в зависимости от числа и объёма проб.
 *
 * zVal — число электронов на молекулу продукта (для NaOH z = 1).
 */
static float sbCurrentEfficiency(float finalConcMolL, float zVal) {
  if (!isfinite(finalConcMolL) || finalConcMolL < 0.0f) return NAN;
  if (!isfinite(sb.chargeC) || sb.chargeC <= 0.0f) return NAN;
  if (!(zVal > 0.0f)) return NAN;
  float vLeft = sbVolumeNow();
  if (!isfinite(vLeft) || vLeft <= 0.0f) return NAN;
  float nTotal = finalConcMolL * vLeft + sbRemovedMol();
  return nTotal * zVal * SB_FARADAY / sb.chargeC;
}

/** То же БЕЗ учёта изъятого — для демонстрации величины ошибки в отчёте.
 *  Функция нужна не для расчёта, а чтобы показать оператору цену поправки. */
static float sbCurrentEfficiencyNaive(float finalConcMolL, float zVal) {
  if (!isfinite(finalConcMolL) || !isfinite(sb.chargeC) || sb.chargeC <= 0.0f) return NAN;
  if (!(zVal > 0.0f)) return NAN;
  float vLeft = sbVolumeNow();
  if (!isfinite(vLeft) || vLeft <= 0.0f) return NAN;
  return finalConcMolL * vLeft * zVal * SB_FARADAY / sb.chargeC;
}

// ---------------------------------------------------------------------------
// ПРИВЯЗКА КРИВОЙ УЭП К ТОЧКАМ ТИТРОВАНИЯ
// ---------------------------------------------------------------------------
/**
 * Коэффициент пересчёта УЭП -> концентрация между двумя точками титрования.
 *
 * Кондуктометрия неселективна: она видит сумму всех ионов и не отличает
 * NaOH от Na2SO4. Справочный коэффициент здесь непригоден — состав смеси
 * меняется по ходу опыта. Но если известны две точки титрования, между
 * ними коэффициент можно ИНТЕРПОЛИРОВАТЬ, и неселективность перестаёт быть
 * препятствием.
 *
 * Расчёт (tools/titration_free.py): при 5 точках привязки остаточная ошибка
 * интерполяции 0.62 %, при 2 точках — 2.5 %.
 */
static float sbConcFromEC(float ecMSm, uint32_t tSec) {
  if (!isfinite(ecMSm) || sb.count == 0) return NAN;
  // ищем ближайшие точки слева и справа
  int8_t iL = -1, iR = -1;
  for (uint8_t i = 0; i < sb.count; i++) {
    if (!sb.rec[i].valid || !isfinite(sb.rec[i].ecMSm)) continue;
    if (sb.rec[i].tSec <= tSec && (iL < 0 || sb.rec[i].tSec > sb.rec[iL].tSec)) iL = (int8_t)i;
    if (sb.rec[i].tSec >= tSec && (iR < 0 || sb.rec[i].tSec < sb.rec[iR].tSec)) iR = (int8_t)i;
  }
  if (iL < 0 && iR < 0) return NAN;
  if (iL < 0) iL = iR;
  if (iR < 0) iR = iL;
  const SampleRecord& L = sb.rec[iL];
  const SampleRecord& R = sb.rec[iR];
  if (!(L.ecMSm > 0.0f) || !(R.ecMSm > 0.0f)) return NAN;
  float kL = L.concMolL / L.ecMSm;
  float kR = R.concMolL / R.ecMSm;
  float k;
  if (iL == iR || R.tSec == L.tSec) {
    k = kL;
  } else {
    float w = (float)(tSec - L.tSec) / (float)(R.tSec - L.tSec);
    if (w < 0.0f) w = 0.0f;
    if (w > 1.0f) w = 1.0f;
    k = kL + (kR - kL) * w;
  }
  return k * ecMSm;
}

/**
 * Контроль выпадения точки титрования.
 *
 * Имея кривую УЭП и несколько точек, можно проверить КАЖДУЮ на выпадение.
 * Одиночная ошибка отбора (недолив пипетки, пузырь в бюретке) становится
 * видимой. При двух точках это принципиально невозможно — не с чем сравнить.
 *
 * Возвращает относительное отклонение точки от предсказания по соседям.
 * NAN, если точек меньше трёх.
 */
static float sbOutlierScore(uint8_t idx) {
  if (idx >= sb.count || !sb.rec[idx].valid) return NAN;
  if (sb.count < 3) return NAN;
  const SampleRecord& P = sb.rec[idx];
  if (!(P.ecMSm > 0.0f)) return NAN;
  // предсказание по двум ближайшим соседям, исключая саму точку
  int8_t a = -1, b = -1;
  for (uint8_t i = 0; i < sb.count; i++) {
    if (i == idx || !sb.rec[i].valid || !(sb.rec[i].ecMSm > 0.0f)) continue;
    if (sb.rec[i].tSec < P.tSec && (a < 0 || sb.rec[i].tSec > sb.rec[a].tSec)) a = (int8_t)i;
    if (sb.rec[i].tSec > P.tSec && (b < 0 || sb.rec[i].tSec < sb.rec[b].tSec)) b = (int8_t)i;
  }
  if (a < 0 || b < 0) return NAN;          // краевую точку так не проверить
  float kA = sb.rec[a].concMolL / sb.rec[a].ecMSm;
  float kB = sb.rec[b].concMolL / sb.rec[b].ecMSm;
  float w = (float)(P.tSec - sb.rec[a].tSec) /
            (float)(sb.rec[b].tSec - sb.rec[a].tSec);
  float kPred = kA + (kB - kA) * w;
  float cPred = kPred * P.ecMSm;
  if (!(cPred > 0.0f)) return NAN;
  return fabsf(P.concMolL - cPred) / cPred;
}

// ---------------------------------------------------------------------------
// ДОПУСК РЕЗУЛЬТАТА
// ---------------------------------------------------------------------------
enum SbVerdict : uint8_t {
  SB_OK = 0,
  SB_WARN_SAMPLING,     // изъято много, но в пределах допустимого
  SB_DENY_SAMPLING,     // изъято больше предела: условия опыта изменились
  SB_DENY_NODATA,       // нет данных для расчёта
};

static const char* SB_VERDICT_NAME[] = {
  "результат достоверен", "изъято значительно",
  "изъято сверх предела: условия опыта изменились", "недостаточно данных"
};

struct SbResult {
  uint8_t verdict;
  float   efficiency;      // выход по току с учётом отборов
  float   efficiencyNaive; // без учёта — для сравнения в отчёте
  float   removedFrac;
  float   correctionPct;   // насколько поправка изменила результат
  char    reason[128];
};

static SbResult sbEvaluate(float finalConcMolL, float zVal) {
  SbResult r; memset(&r, 0, sizeof(r));
  r.efficiency = r.efficiencyNaive = r.removedFrac = r.correctionPct = NAN;

  r.efficiency = sbCurrentEfficiency(finalConcMolL, zVal);
  r.efficiencyNaive = sbCurrentEfficiencyNaive(finalConcMolL, zVal);
  r.removedFrac = sbRemovedFrac();

  if (!isfinite(r.efficiency)) {
    r.verdict = SB_DENY_NODATA;
    snprintf(r.reason, sizeof(r.reason),
             "нет заряда, объёма или концентрации для расчёта");
    return r;
  }
  if (isfinite(r.efficiencyNaive) && r.efficiency > 0.0f)
    r.correctionPct = (r.efficiency - r.efficiencyNaive) / r.efficiency * 100.0f;

  if (isfinite(r.removedFrac) && r.removedFrac > SB_MAX_REMOVED_FRAC) {
    r.verdict = SB_DENY_SAMPLING;
    snprintf(r.reason, sizeof(r.reason),
             "изъято %.0f %% объёма при пределе %.0f %%: плотность тока на "
             "единицу объёма изменилась",
             (double)(r.removedFrac * 100.0f), (double)(SB_MAX_REMOVED_FRAC * 100.0f));
    return r;
  }
  if (isfinite(r.removedFrac) && r.removedFrac > 0.5f * SB_MAX_REMOVED_FRAC) {
    r.verdict = SB_WARN_SAMPLING;
    snprintf(r.reason, sizeof(r.reason),
             "изъято %.0f %% объёма; поправка изменила выход на %.1f %%",
             (double)(r.removedFrac * 100.0f), (double)r.correctionPct);
    return r;
  }
  r.verdict = SB_OK;
  snprintf(r.reason, sizeof(r.reason),
           "изъято %.1f %% объёма; поправка %.1f %%",
           (double)(r.removedFrac * 100.0f), (double)r.correctionPct);
  return r;
}
