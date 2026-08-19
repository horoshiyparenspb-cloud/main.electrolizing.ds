// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// mem_guard.h — КОНТРОЛЬ РЕСУРСОВ ПАМЯТИ
// ----------------------------------------------------------------------------
// ТРЕБОВАНИЯ ТЗ: R-01..R-05, D-03.
//
// ЗАЧЕМ ОТДЕЛЬНЫЙ МОДУЛЬ. В Build 5 память измерялась россыпью вызовов
// dumpMem() в разных местах setup(), а выводы делались человеком постфактум,
// по логам, присланным со стенда. Из-за этого:
//   * нехватка памяти обнаруживалась только когда что-то уже отказало;
//   * не было понятно, ЧТО именно съело ресурс — приходилось вычитать
//     значения из соседних строк лога вручную;
//   * требования «должно оставаться N байт» существовали в документе,
//     но нигде не проверялись самим прибором.
//
// Здесь этапы инициализации регистрируются явно, расход считается сам,
// а требования R-01/R-02 проверяются НА ПЛАТЕ и попадают в статус. Если
// бюджет нарушен, прибор скажет об этом сам, а не будет молча деградировать.
//
// ПОЧЕМУ ПРОВЕРЯЕТСЯ И НЕПРЕРЫВНЫЙ БЛОК, А НЕ ТОЛЬКО СУММА.
// Отказ Build 5 выглядел так: свободно 30 476 Б, но крупнейший блок 22 516 Б,
// а USB Host просит 26 000 Б ОДНИМ куском -> ESP_ERR_NO_MEM. Сумма ничего
// не гарантирует при фрагментированной куче: это ровно тот случай, когда
// «памяти хватает» и «памяти нет» одновременно истинны.
// ============================================================================
#pragma once

#define MEM_GUARD_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>

// Требования ТЗ, раздел 3.2. Числа — не пожелание, а критерий приёмки.
#define MEM_REQ_FREE_MIN     25000u   // R-01
#define MEM_REQ_LARGEST_MIN  15000u   // R-02

#define MEM_STAGE_MAX 8

struct MemStage {
  char     name[20];
  uint32_t intFree;
  uint32_t intLargest;
  uint32_t psramFree;
};

static MemStage memStages[MEM_STAGE_MAX];
static uint8_t  memStageCount = 0;
// R-03: базовая точка для контроля утечки — снимок сразу после setup().
static uint32_t memBaselineFree = 0;
static uint32_t memMinFreeSeen  = 0xFFFFFFFFu;
static bool     memBudgetOk     = false;
static char     memBudgetWhy[64] = "";

/**
 * Проверка бюджета по требованиям R-01/R-02.
 * Отделена от железа ради хостовых тестов: критерий приёмки должен
 * проверяться до выезда к стенду, а не по факту отказа.
 */
static bool memBudgetCheck(uint32_t intFree, uint32_t intLargest,
                           char* why, size_t whyLen) {
  if (why && whyLen) why[0] = 0;
  if (intFree < MEM_REQ_FREE_MIN) {
    if (why && whyLen)
      snprintf(why, whyLen, "R-01: free %u < %u", (unsigned)intFree, (unsigned)MEM_REQ_FREE_MIN);
    return false;
  }
  // Отдельная проверка непрерывного блока — см. шапку: сумма не спасает.
  if (intLargest < MEM_REQ_LARGEST_MIN) {
    if (why && whyLen)
      snprintf(why, whyLen, "R-02: largest %u < %u", (unsigned)intLargest, (unsigned)MEM_REQ_LARGEST_MIN);
    return false;
  }
  return true;
}

/**
 * Признак утечки (R-03).
 * Сравнивается ТЕКУЩИЙ минимум с базовым уровнем: единичный провал во время
 * обработки запроса — норма, устойчивое снижение — нет.
 * Порог 4 КБ выбран как заведомо больший, чем разброс от обработки одного
 * HTTP-запроса (замер Build 5: колебания в пределах ~1 КБ).
 */
static bool memLeakSuspected(uint32_t baseline, uint32_t minSeen) {
  if (baseline == 0) return false;
  return (baseline > minSeen) && (baseline - minSeen > 4096);
}

#ifdef ARDUINO
#include <esp_heap_caps.h>

/** Регистрация этапа инициализации с автоматическим расчётом расхода. */
static void memStage(const char* name) {
  uint32_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  uint32_t l = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  uint32_t p = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

  int32_t delta = 0;
  if (memStageCount > 0) delta = (int32_t)f - (int32_t)memStages[memStageCount - 1].intFree;

  if (memStageCount < MEM_STAGE_MAX) {
    MemStage &s = memStages[memStageCount++];
    snprintf(s.name, sizeof(s.name), "%s", name);
    s.intFree = f; s.intLargest = l; s.psramFree = p;
  }
  Serial.printf("[MEM] %-14s INT free=%6u largest=%6u  PSRAM=%7u  %+d\n",
                name, (unsigned)f, (unsigned)l, (unsigned)p, (int)delta);
}

/** Итог после setup(): проверка требований и фиксация базовой линии. */
static void memFinalize() {
  uint32_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  uint32_t l = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  memBaselineFree = f;
  memMinFreeSeen  = f;
  memBudgetOk = memBudgetCheck(f, l, memBudgetWhy, sizeof(memBudgetWhy));

  Serial.println("[MEM] --- бюджет по ТЗ ---");
  Serial.printf("[MEM] R-01 free    %6u  (нужно >= %u)  %s\n",
                (unsigned)f, MEM_REQ_FREE_MIN, f >= MEM_REQ_FREE_MIN ? "OK" : "НАРУШЕН");
  Serial.printf("[MEM] R-02 largest %6u  (нужно >= %u)  %s\n",
                (unsigned)l, MEM_REQ_LARGEST_MIN, l >= MEM_REQ_LARGEST_MIN ? "OK" : "НАРУШЕН");
  if (!memBudgetOk) {
    // D-03: явный отказ с причиной вместо тихой деградации.
    Serial.printf("[MEM] ВНИМАНИЕ: %s\n", memBudgetWhy);
    Serial.println("[MEM] Работа продолжится, но отказы вероятны. Смотрите /api/mem");
  }
}

/** Вызывать из loop(): отслеживание минимума для контроля утечки. */
static void memPoll() {
  static uint32_t last = 0;
  if (millis() - last < 5000) return;
  last = millis();
  uint32_t f = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (f < memMinFreeSeen) memMinFreeSeen = f;
}

static String memReportJson() {
  String s = "{\"stages\":[";
  for (uint8_t i = 0; i < memStageCount; i++) {
    char b[128];
    snprintf(b, sizeof(b),
      "%s{\"name\":\"%s\",\"free\":%lu,\"largest\":%lu,\"psram\":%lu}",
      i ? "," : "", memStages[i].name,
      (unsigned long)memStages[i].intFree,
      (unsigned long)memStages[i].intLargest,
      (unsigned long)memStages[i].psramFree);
    s += b;
  }
  s += "],";
  char t[256];
  snprintf(t, sizeof(t),
    "\"now_free\":%lu,\"now_largest\":%lu,\"baseline\":%lu,\"min_seen\":%lu,"
    "\"budget_ok\":%s,\"budget_why\":\"%s\",\"leak_suspected\":%s,"
    "\"req_free\":%u,\"req_largest\":%u}",
    (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
    (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
    (unsigned long)memBaselineFree, (unsigned long)memMinFreeSeen,
    memBudgetOk ? "true" : "false", memBudgetWhy,
    memLeakSuspected(memBaselineFree, memMinFreeSeen) ? "true" : "false",
    MEM_REQ_FREE_MIN, MEM_REQ_LARGEST_MIN);
  s += t;
  return s;
}
#endif // ARDUINO
