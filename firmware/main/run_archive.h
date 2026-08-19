// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// run_archive.h — АРХИВ ОПЫТОВ И ГЕНЕРАТОР ОТЧЁТА
// ----------------------------------------------------------------------------
// ЗАЧЕМ. run_lifecycle.h работает с ОДНИМ текущим опытом. Но требование
// заказчика — вносить данные титрования позже, «через архив опытов». Значит
// нужно хранилище: опыт закрывается, стенд занимают следующим, а результаты
// титрования первого приходят из лаборатории через день-два.
//
// *** ЧТО ИМЕННО ХРАНИТЬ ***
// Соблазн хранить всё подряд. Но опыт длится 4 часа при опросе 1 Гц — это
// 14 400 точек на канал, 13 каналов, около 750 КБ на опыт в бинарном виде.
// Хранить в NVS невозможно, а SD-карта в списке нереализованного.
// Поэтому здесь хранится СВОДКА: то, без чего нельзя выпустить отчёт.
// Сырые кривые остаются в telemetry_buffer.h и уходят на главный по сети.
//
// Размер записи ~200 Б, 32 опыта = 6.4 КБ — помещается в NVS.
// Этого хватает на месяц работы при 1-2 опытах в день.
//
// *** ПОЧЕМУ ОТЧЁТ ФОРМИРУЕТСЯ ЗДЕСЬ, А НЕ В ВЕБ-СЛОЕ ***
// Отчёт должен показывать ДВЕ величины: исходную (по приборам) и
// скорректированную (по титрованию). Их расхождение — метрологический факт,
// который нельзя оставлять на усмотрение оформителя. Формирование текста
// рядом с расчётом гарантирует, что колонки не разъедутся.
// ============================================================================
#pragma once

#define RUN_ARCHIVE_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#define RA_MAX_RUNS      32
#define RA_MAX_TITR_PTS   8

// Одна точка титрования в архивной записи (компактнее, чем в lifecycle).
struct ArcTitration {
  uint32_t tSec;
  float    concMolL;
  float    aliquotL;
  float    phAtPoint;      // показание pH в этот момент
  float    ecAtPoint;      // показание УЭП
  uint8_t  valid;
};

// Сводка опыта. Всё, что нужно для отчёта.
struct ArchivedRun {
  uint32_t runId;
  uint32_t startUnix;
  uint32_t durationSec;
  float    volumeL;         // начальный объём католита
  float    chargeC;         // накопленный заряд
  float    energyWh;
  float    tempMeanC;

  // Результат ПО ПРИБОРАМ (без коррекции)
  float    concByEc;        // концентрация по УЭП на момент окончания
  float    concByPh;        // концентрация по pH
  float    etaByInstruments;

  // Результат ПО ТИТРОВАНИЮ (скорректированный)
  float    concByTitration;
  float    etaCorrected;

  ArcTitration titr[RA_MAX_TITR_PTS];
  uint8_t  titrCount;
  uint8_t  hasInitial;
  uint8_t  hasFinal;
  uint8_t  phase;           // RunPhase из run_lifecycle.h
  uint8_t  profile;         // ProfilePreset: чем измеряли
  // 40 байт, а не 16: в UTF-8 кириллический символ занимает 2 байта, и
  // «Иванов А.С.» (11 символов, 19 байт) обрезалось до «Иванов А».
  // Обнаружено на демонстрационном отчёте. 40 байт = 19 символов кириллицей.
  char     operatorName[40];
  char     note[64];
  uint8_t  valid;
};

struct RunArchive {
  ArchivedRun run[RA_MAX_RUNS];
  uint8_t     count;
  uint8_t     head;          // кольцевая запись: индекс следующей
};

static RunArchive arc;

static void raReset() { memset(&arc, 0, sizeof(arc)); }

/** Поиск опыта по идентификатору. RA_MAX_RUNS если нет. */
static uint8_t raIndexOf(uint32_t runId) {
  for (uint8_t i = 0; i < RA_MAX_RUNS; i++)
    if (arc.run[i].valid && arc.run[i].runId == runId) return i;
  return RA_MAX_RUNS;
}

/**
 * Помещение опыта в архив.
 *
 * КОЛЬЦЕВАЯ ЗАПИСЬ С ОГОВОРКОЙ: опыт, ожидающий титрования, НЕ вытесняется.
 * Иначе результат многочасовой работы пропал бы просто потому, что стенд
 * успели занять 32 раза. Вытесняются только завершённые.
 */
static uint8_t raStore(const ArchivedRun& r) {
  uint8_t existing = raIndexOf(r.runId);
  if (existing < RA_MAX_RUNS) { arc.run[existing] = r; return existing; }

  // ищем свободное место либо завершённый опыт для вытеснения
  for (uint8_t k = 0; k < RA_MAX_RUNS; k++) {
    uint8_t i = (uint8_t)((arc.head + k) % RA_MAX_RUNS);
    if (!arc.run[i].valid) {
      arc.run[i] = r;
      arc.head = (uint8_t)((i + 1) % RA_MAX_RUNS);
      if (arc.count < RA_MAX_RUNS) arc.count++;
      return i;
    }
  }
  // свободных нет: вытесняем самый старый ЗАВЕРШЁННЫЙ
  int8_t victim = -1;
  uint32_t oldest = 0xFFFFFFFFu;
  for (uint8_t i = 0; i < RA_MAX_RUNS; i++) {
    if (!arc.run[i].valid) continue;
    bool awaiting = !(arc.run[i].hasInitial && arc.run[i].hasFinal);
    if (awaiting) continue;                    // ждёт титрования — не трогаем
    if (arc.run[i].startUnix < oldest) { oldest = arc.run[i].startUnix; victim = (int8_t)i; }
  }
  if (victim < 0) return RA_MAX_RUNS;          // архив забит ожидающими
  arc.run[victim] = r;
  return (uint8_t)victim;
}

/** Сколько опытов ждёт ввода титрования. */
static uint8_t raAwaitingCount() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < RA_MAX_RUNS; i++)
    if (arc.run[i].valid && !(arc.run[i].hasInitial && arc.run[i].hasFinal)) n++;
  return n;
}

/**
 * Довнесение точки титрования в архивный опыт.
 * Именно это имеется в виду под «ввести позже через архив».
 */
static bool raAddTitration(uint32_t runId, uint32_t tSec, float concMolL,
                           float aliquotL, float phAt, float ecAt) {
  uint8_t i = raIndexOf(runId);
  if (i >= RA_MAX_RUNS) return false;
  ArchivedRun& R = arc.run[i];
  if (R.titrCount >= RA_MAX_TITR_PTS) return false;
  if (!isfinite(concMolL) || concMolL < 0.0f || concMolL > 20.0f) return false;
  ArcTitration& t = R.titr[R.titrCount++];
  t.tSec = tSec; t.concMolL = concMolL; t.aliquotL = aliquotL;
  t.phAtPoint = phAt; t.ecAtPoint = ecAt; t.valid = 1;
  if (tSec == 0) R.hasInitial = 1;
  if (tSec >= R.durationSec && R.durationSec > 0) R.hasFinal = 1;
  return true;
}

/** Пересчёт выхода по току после ввода титрования.
 *  Учитывает изъятое пробами — см. sample_balance.h. */
static bool raRecompute(uint32_t runId, float zVal) {
  uint8_t i = raIndexOf(runId);
  if (i >= RA_MAX_RUNS) return false;
  ArchivedRun& R = arc.run[i];
  if (!R.hasFinal || !(R.chargeC > 0.0f) || !(zVal > 0.0f)) return false;

  // конечная концентрация — последняя точка титрования
  float cFinal = NAN; uint32_t tLast = 0;
  float removedMol = 0.0f, vLeft = R.volumeL;
  for (uint8_t k = 0; k < R.titrCount; k++) {
    if (!R.titr[k].valid) continue;
    removedMol += R.titr[k].concMolL * R.titr[k].aliquotL;
    vLeft -= R.titr[k].aliquotL;
    if (R.titr[k].tSec >= tLast) { tLast = R.titr[k].tSec; cFinal = R.titr[k].concMolL; }
  }
  if (!isfinite(cFinal) || vLeft <= 0.0f) return false;
  R.concByTitration = cFinal;
  R.etaCorrected = (cFinal * vLeft + removedMol) * zVal * 96485.33f / R.chargeC;
  return true;
}

// ---------------------------------------------------------------------------
// ГЕНЕРАТОР ОТЧЁТА
// ---------------------------------------------------------------------------
/**
 * Полный отчёт с ДВУМЯ колонками: по приборам и по титрованию.
 *
 * Показывать только скорректированное значение было бы удобнее, но неверно:
 * расхождение колонок — это и есть характеристика измерительного тракта.
 * Если оно велико, значит приборы врут, и следующий опыт надо начинать
 * с калибровки. Спрятав это, мы лишили бы оператора обратной связи.
 *
 * Возвращает число записанных символов либо 0 при отказе.
 */
static size_t raFormatReport(uint32_t runId, char* out, size_t outLen) {
  if (!out || outLen < 256) return 0;
  uint8_t i = raIndexOf(runId);
  if (i >= RA_MAX_RUNS) {
    // Буфер здесь заведомо >= 256 (проверено выше), поэтому строка влезает.
    snprintf(out, outLen, "опыт %lu не найден в архиве\n", (unsigned long)runId);
    return strlen(out);
  }
  const ArchivedRun& R = arc.run[i];

  if (!(R.hasInitial && R.hasFinal)) {
    snprintf(out, outLen,
      "ОТЧЁТ ПО ОПЫТУ %lu — НЕ ГОТОВ\n"
      "----------------------------------------\n"
      "Отсутствуют данные титрования: %s%s\n"
      "Полный отчёт будет доступен после их ввода.\n"
      "Внести можно в любой момент через архив опытов.\n",
      (unsigned long)R.runId,
      R.hasInitial ? "" : "исходного раствора",
      R.hasFinal ? "" : (R.hasInitial ? "конечного раствора" : ", конечного раствора"));
    return strlen(out);
  }

  float devPct = NAN;
  if (isfinite(R.etaByInstruments) && R.etaCorrected > 0.0f)
    devPct = (R.etaByInstruments - R.etaCorrected) / R.etaCorrected * 100.0f;

  float concDevPct = NAN;
  if (isfinite(R.concByEc) && R.concByTitration > 0.0f)
    concDevPct = (R.concByEc - R.concByTitration) / R.concByTitration * 100.0f;

  size_t n = snprintf(out, outLen,
    "ОТЧЁТ ПО ОПЫТУ %lu\n"
    "========================================\n"
    "Оператор        : %s\n"
    "Длительность    : %lu с (%.2f ч)\n"
    "Объём католита  : %.3f л\n"
    "Заряд           : %.1f Кл\n"
    "Средняя темп.   : %.1f C\n"
    "\n"
    "РЕЗУЛЬТАТ                 ПО ПРИБОРАМ   ПО ТИТРОВАНИЮ   РАСХОЖДЕНИЕ\n"
    "----------------------------------------------------------------\n"
    "c(NaOH), моль/л           %11.4f   %13.4f   %+9.1f %%\n"
    "Выход по току, %%          %11.2f   %13.2f   %+9.1f %%\n"
    "\n"
    "Точек титрования: %u (изъято %.1f мл)\n",
    (unsigned long)R.runId,
    R.operatorName[0] ? R.operatorName : "не указан",
    (unsigned long)R.durationSec, R.durationSec / 3600.0,
    (double)R.volumeL, (double)R.chargeC, (double)R.tempMeanC,
    (double)(isfinite(R.concByEc) ? R.concByEc : 0.0f),
    (double)R.concByTitration,
    (double)(isfinite(concDevPct) ? concDevPct : 0.0f),
    (double)(isfinite(R.etaByInstruments) ? R.etaByInstruments * 100.0f : 0.0f),
    (double)(R.etaCorrected * 100.0f),
    (double)(isfinite(devPct) ? devPct : 0.0f),
    R.titrCount, (double)([&]{ float v=0; for(uint8_t k=0;k<R.titrCount;k++) if(R.titr[k].valid) v+=R.titr[k].aliquotL; return v*1000.0f; }()));

  if (n >= outLen) return outLen - 1;

  // Замечание о качестве измерений — главная польза двух колонок.
  const char* verdict;
  if (!isfinite(concDevPct))            verdict = "нет данных приборов для сверки";
  else if (fabsf(concDevPct) <= 3.0f)   verdict = "приборы согласуются с титрованием, тракт исправен";
  else if (fabsf(concDevPct) <= 10.0f)  verdict = "расхождение выше допуска: калибровать перед следующим опытом";
  else                                  verdict = "РАСХОЖДЕНИЕ ВЕЛИКО: провести диагностический прогон";

  n += snprintf(out + n, outLen - n,
    "\nЗАКЛЮЧЕНИЕ: %s\n"
    "\nЗа результат принимается величина ПО ТИТРОВАНИЮ.\n"
    "Показания приборов приведены для оценки состояния тракта.\n",
    verdict);
  return (n < outLen) ? n : outLen - 1;
}

/** Компактная строка для списка опытов в интерфейсе. */
static void raFormatListItem(uint8_t idx, char* out, size_t outLen) {
  if (idx >= RA_MAX_RUNS || !arc.run[idx].valid) { snprintf(out, outLen, ""); return; }
  const ArchivedRun& R = arc.run[idx];
  bool ready = R.hasInitial && R.hasFinal;
  snprintf(out, outLen, "#%lu  %.1f ч  %s  %s",
           (unsigned long)R.runId, R.durationSec / 3600.0,
           ready ? "готов" : "ЖДЁТ ТИТРОВАНИЯ",
           ready ? "" : (R.hasInitial ? "(нет конечного)" : "(нет исходного)"));
}
