// [build6.00] Жизненный цикл опыта, допуск к отчёту и диагностика.
// Главное: полный отчёт НЕ выдаётся, пока не введены данные титрования
// исходного и конечного растворов; расхождение на старте классифицируется
// по причине, а не сводится к общему совету «перекалибруйте».
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails = 0;
static void chk(const char* n, bool ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", n); if (!ok) fails++; }
static bool near_(float a, float b, float e) { return fabsf(a - b) < e; }

#include "../../firmware/main/run_lifecycle.h"
#include "../../firmware/main/diagnostics.h"

int main() {
  printf("=== BUILD6 ЖИЗНЕННЫЙ ЦИКЛ ОПЫТА И ДИАГНОСТИКА ===\n\n");

  printf("1) ГЛАВНОЕ: отчёт закрыт, пока нет данных титрования\n");
  {
    rlReset(1, 0.500f);
    run.phase = RUN_ACTIVE;
    char why[192];
    chk("во время опыта отчёта нет", rlReportAllowed(why, sizeof(why)) == REP_NOT_FINISHED);
    printf("       %s\n", why);

    rlFinishRun(14400);
    printf("       после снятия тока фаза: %s\n", RUN_PHASE_NAME[run.phase]);
    chk("фаза = ожидание титрования", run.phase == RUN_AWAIT_TITRATION);
    chk("отчёт закрыт: нет исходного", rlReportAllowed(why, sizeof(why)) == REP_NEED_INITIAL);
    printf("       %s\n", why);

    InstrumentSnapshot s{}; s.phValue = 13.5f; s.ecMSm = 100.0f;
    s.ecConcMolL = 0.50f; s.tempC = 25.0f; s.valid = 1;
    rlAddTitration(0, 0.500f, 0.005f, 0.4f, "Иванов", &s);
    chk("теперь не хватает конечного", rlReportAllowed(why, sizeof(why)) == REP_NEED_FINAL);
    printf("       %s\n", why);

    InstrumentSnapshot f{}; f.phValue = 13.7f; f.ecMSm = 140.0f;
    f.ecConcMolL = 0.70f; f.tempC = 25.0f; f.valid = 1;
    rlSetFinalTitration(0.700f, 0.4f, "Иванов", &f);
    chk("отчёт разрешён", rlReportAllowed(why, sizeof(why)) == REP_READY);
    printf("       %s\n", why);
  }

  printf("\n2) Ввод через архив: опыт закрывается задним числом\n");
  {
    rlReset(2, 0.500f);
    run.phase = RUN_ACTIVE;
    rlFinishRun(14400);
    chk("висит в ожидании", run.phase == RUN_AWAIT_TITRATION);
    chk("досрочно закрыть нельзя", !rlCompleteFromArchive());

    InstrumentSnapshot s{}; s.phValue = 13.5f; s.ecConcMolL = 0.50f; s.valid = 1;
    rlAddTitration(0, 0.500f, 0.005f, 0.4f, "Петров", &s);
    rlSetFinalTitration(0.700f, 0.4f, "Петров", &s);
    chk("теперь закрывается", rlCompleteFromArchive());
    chk("фаза = завершён", run.phase == RUN_COMPLETE);
    printf("       (данные можно внести спустя дни — опыт ждёт, а не пропадает)\n");
  }

  printf("\n3) Подготовка: сверка приборов с исходным титрованием\n");
  {
    rlReset(3, 0.500f);
    char why[192];
    PrepResult p = rlCheckPrepare(0.15f, 0.68f);
    printf("       без титрования: %s\n", PREP_VERDICT_NAME[p.verdict]);
    chk("пуск запрещён", p.verdict == PREP_NEED_TITRATION);
    printf("       %s\n", p.reason);

    // Приборы согласны с титрованием
    float cTrue = 0.500f;
    float phExp = rlExpectedPh(cTrue, 0.68f);
    printf("       c = %.3f М -> ожидаемый pH %.3f\n", cTrue, phExp);
    InstrumentSnapshot s{};
    s.phValue = phExp + 0.03f; s.ecConcMolL = cTrue * 1.01f; s.valid = 1;
    rlAddTitration(0, cTrue, 0.005f, 0.4f, "Иванов", &s);
    p = rlCheckPrepare(0.15f, 0.68f);
    printf("       расхождение pH %+.3f, УЭП %+.1f %%\n", p.phDev, p.ecDevPct);
    chk("пуск разрешён", p.verdict == PREP_OK);
    printf("       %s\n", p.reason);
  }

  printf("\n4) Приборы не сходятся -> пуск блокируется\n");
  {
    rlReset(4, 0.500f);
    float cTrue = 0.500f;
    float phExp = rlExpectedPh(cTrue, 0.68f);
    InstrumentSnapshot s{};
    s.phValue = phExp + 0.45f;          // грубое расхождение
    s.ecConcMolL = cTrue; s.valid = 1;
    rlAddTitration(0, cTrue, 0.005f, 0.4f, "Иванов", &s);
    PrepResult p = rlCheckPrepare(0.15f, 0.68f);
    printf("       %s\n", p.reason);
    chk("пуск запрещён", p.verdict == PREP_MISMATCH);
    chk("по одной точке причина не названа", p.mismatchKind == MM_INSUFFICIENT);
    printf("       (это честно: по одной точке смещение от крутизны\n");
    printf("        не отличить — нужен диагностический прогон)\n");

    // УЭП тоже проверяется
    rlReset(5, 0.500f);
    InstrumentSnapshot s2{};
    s2.phValue = phExp; s2.ecConcMolL = cTrue * 1.10f; s2.valid = 1;
    rlAddTitration(0, cTrue, 0.005f, 0.4f, "Иванов", &s2);
    p = rlCheckPrepare(0.15f, 0.68f);
    chk("УЭП вне допуска ловится", p.verdict == PREP_MISMATCH);
    printf("       %s\n", p.reason);
  }

  printf("\n5) КЛЮЧЕВОЕ: три причины расхождения различаются\n");
  {
    float conc[5] = { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f };

    // а) постоянное смещение
    float devOffset[5] = { 0.30f, 0.31f, 0.29f, 0.30f, 0.31f };
    MismatchReport m = rlClassifyMismatch(devOffset, 5, conc, 0.15f);
    printf("       [смещение]  %s\n", MM_KIND_NAME[m.kind]);
    printf("                   %s\n", m.advice);
    chk("распознано смещение", m.kind == MM_OFFSET);
    chk("совет про калибровку", strstr(m.advice, "перекалибруйте") != nullptr);

    // б) ошибка крутизны: отклонение растёт с концентрацией
    float devSlope[5] = { 0.05f, 0.15f, 0.25f, 0.35f, 0.45f };
    m = rlClassifyMismatch(devSlope, 5, conc, 0.15f);
    printf("       [крутизна]  %s\n", MM_KIND_NAME[m.kind]);
    printf("                   %s\n", m.advice);
    chk("распознана крутизна", m.kind == MM_SLOPE);
    chk("совет про две точки", strstr(m.advice, "ДВУМ") != nullptr);

    // в) случайный разброс: калибровка не поможет
    float devScatter[5] = { 0.40f, -0.35f, 0.30f, -0.45f, 0.25f };
    m = rlClassifyMismatch(devScatter, 5, conc, 0.15f);
    printf("       [разброс]   %s\n", MM_KIND_NAME[m.kind]);
    printf("                   %s\n", m.advice);
    chk("распознан разброс", m.kind == MM_SCATTER);
    chk("сказано, что калибровка НЕ поможет",
        strstr(m.advice, "НЕ ПОМОЖЕТ") != nullptr);

    // г) всё в норме
    float devOk[5] = { 0.02f, -0.03f, 0.01f, 0.02f, -0.01f };
    m = rlClassifyMismatch(devOk, 5, conc, 0.15f);
    chk("норма распознана", m.kind == MM_NONE);
    chk("одна точка -> недостаточно", rlClassifyMismatch(devOk, 1, conc, 0.15f).kind == MM_INSUFFICIENT);
    printf("       (без этого разделения совет «перекалибруйте» давался бы\n");
    printf("        и там, где дефект в монтаже)\n");
  }

  printf("\n6) Диагностика pH: тракт проверяется РАНЬШЕ электрода\n");
  {
    // Шумящий тракт при формально хороших смещении и крутизне
    PhDiagResult d = dgAnalyzePh(5.0f, 99.0f, 15.0f, 1.0f, 2.5f, 0.02f);
    printf("       шум 2.5 мВ: %s / %s\n", DG_VERDICT_NAME[d.verdict], DF_FAULT_NAME[d.fault]);
    chk("вердикт — неисправность тракта", d.fault == DF_TRACT_NOISE);
    chk("сказано, что дефект НЕ в электроде", strstr(d.note, "НЕ в") != nullptr);
    printf("       %s\n", d.note);
    printf("       (при шумящем тракте смещение и крутизна недостоверны,\n");
    printf("        поэтому судить об электроде нельзя)\n");

    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ: перенос проверки тракта в конец функции
    // тест НЕ ронял, потому что в случае выше прочие параметры были в норме
    // и до них дело просто не доходило. Нужен случай, где шумит тракт И
    // одновременно плох электрод: тогда порядок проверок становится виден.
    // Это типичная ситуация — плохой контакт даёт и шум, и ложное смещение.
    PhDiagResult both = dgAnalyzePh(70.0f, 85.0f, 90.0f, 12.0f, 3.0f, 0.5f);
    printf("       шум 3 мВ + крутизна 85 %% + смещение 70 мВ -> %s\n",
           DF_FAULT_NAME[both.fault]);
    chk("сообщается ТРАКТ, а не электрод", both.fault == DF_TRACT_NOISE);
    printf("       (иначе оператор заменит исправный электрод, а шум останется)\n");
  }

  printf("\n7) Диагностика pH: разные дефекты — разные советы\n");
  {
    struct { const char* n; float off, slope, t90, drift, noise; uint8_t wantFault; } t[] = {
      { "всё в норме",           5.0f,  99.0f, 12.0f, 1.0f, 0.2f, DF_NONE },
      { "крутизна 88 %",         5.0f,  88.0f, 12.0f, 1.0f, 0.2f, DF_ELECTRODE_SLOPE },
      { "смещение 60 мВ",       60.0f,  98.0f, 12.0f, 1.0f, 0.2f, DF_ELECTRODE_OFFSET },
      { "отклик 90 с",           5.0f,  98.0f, 90.0f, 1.0f, 0.2f, DF_ELECTRODE_SLOW },
      { "дрейф 9 мВ/сут",        5.0f,  98.0f, 12.0f, 9.0f, 0.2f, DF_ELECTRODE_DRIFT },
      { "крутизна 105 % (!)",    5.0f, 105.0f, 12.0f, 1.0f, 0.2f, DF_CELL_LINEARITY },
    };
    for (auto& x : t) {
      PhDiagResult d = dgAnalyzePh(x.off, x.slope, x.t90, x.drift, x.noise, 0.02f);
      printf("       %-20s -> %-10s %s\n", x.n, DG_VERDICT_NAME[d.verdict],
             DF_FAULT_NAME[d.fault]);
      chk("дефект определён верно", d.fault == x.wantFault);
    }
    // Крутизна ниже предела — калибровка не спасёт
    PhDiagResult d = dgAnalyzePh(5.0f, 88.0f, 12.0f, 1.0f, 0.2f, 0.02f);
    chk("сказано про замену", strstr(d.note, "замена") != nullptr);
    chk("сказано, что калибровка не поможет", strstr(d.note, "НЕ ПОМОЖЕТ") != nullptr);
  }

  printf("\n8) Два порога дрейфа: предупреждение и отказ\n");
  {
    // Расчёт tolerance_calc.py: 3 мВ/сут — граница нормы, 7 — предел бюджета
    PhDiagResult a = dgAnalyzePh(5.0f, 98.0f, 12.0f, 2.0f, 0.2f, 0.02f);
    PhDiagResult b = dgAnalyzePh(5.0f, 98.0f, 12.0f, 5.0f, 0.2f, 0.02f);
    PhDiagResult c = dgAnalyzePh(5.0f, 98.0f, 12.0f, 9.0f, 0.2f, 0.02f);
    printf("       2 мВ/сут -> %s\n", DG_VERDICT_NAME[a.verdict]);
    printf("       5 мВ/сут -> %s\n", DG_VERDICT_NAME[b.verdict]);
    printf("       9 мВ/сут -> %s\n", DG_VERDICT_NAME[c.verdict]);
    chk("2 мВ/сут — норма", a.verdict == DG_OK);
    chk("5 мВ/сут — предупреждение", b.verdict == DG_WARN);
    chk("9 мВ/сут — отказ", c.verdict == DG_FAIL);
    printf("       (порог 7 вычислен: выше него дрейф становится главной\n");
    printf("        статьёй бюджета; 3 — справочная граница нормы)\n");
  }

  printf("\n9) Диагностика EC по двум стандартам KCl\n");
  {
    // Норма: оба стандарта читаются верно
    EcDiagResult e = dgAnalyzeEc(12.88f, 12.88f, 111.8f, 111.8f, 50.0f, 1.0f);
    printf("       норма: %s | %s\n", DG_VERDICT_NAME[e.verdict], e.note);
    chk("канал исправен", e.verdict == DG_OK);

    // Уход константы: оба стандарта смещены одинаково
    e = dgAnalyzeEc(12.88f, 12.40f, 111.8f, 107.6f, 50.0f, 1.0f);
    printf("       уход K: %s (%.1f %%)\n", DF_FAULT_NAME[e.fault], e.kDevPct);
    chk("распознан уход константы", e.fault == DF_CELL_CONSTANT);

    // Нелинейность: верхний стандарт занижен сильнее нижнего
    e = dgAnalyzeEc(12.88f, 12.88f, 111.8f, 100.0f, 50.0f, 1.0f);
    printf("       нелинейность %.1f %%: %s\n", e.linErrPct, DF_FAULT_NAME[e.fault]);
    chk("распознана нелинейность", e.fault == DF_CELL_LINEARITY);
    chk("названа поляризация", strstr(e.note, "поляризация") != nullptr);
    printf("       (по ОДНОМУ стандарту уход константы от нелинейности\n");
    printf("        отличить невозможно — потому и нужны два)\n");

    // Дрейф ячейки
    e = dgAnalyzeEc(12.88f, 12.88f, 111.8f, 111.8f, 50.0f, 8.0f);
    chk("дрейф ячейки ловится", e.verdict == DG_FAIL);
    chk("совет про зачистку", strstr(e.note, "ачист") != nullptr);
  }

  printf("\n10) Сводное заключение объясняет отказы одной причиной\n");
  {
    // Три канала «неисправны», но у всех шум тракта — чинить надо монтаж
    uint8_t v1[3] = { DG_FAIL, DG_FAIL, DG_FAIL };
    uint8_t f1[3] = { DF_TRACT_NOISE, DF_TRACT_NOISE, DF_ELECTRODE_OFFSET };
    DiagSummary s = dgSummarize(v1, f1, 3);
    printf("       %s\n", s.conclusion);
    chk("шум тракта вынесен в заключение", strstr(s.conclusion, "ШУМ ТРАКТА") != nullptr);
    chk("сказано не трогать электроды", strstr(s.conclusion, "Прежде чем") != nullptr);

    uint8_t v2[3] = { DG_OK, DG_WARN, DG_OK };
    uint8_t f2[3] = { DF_NONE, DF_ELECTRODE_OFFSET, DF_NONE };
    s = dgSummarize(v2, f2, 3);
    printf("       %s\n", s.conclusion);
    chk("предупреждение отражено", s.worstVerdict == DG_WARN);
    chk("счётчики верны", s.channelsOk == 2 && s.channelsWarn == 1);

    uint8_t v3[2] = { DG_OK, DG_OK };
    uint8_t f3[2] = { DF_NONE, DF_NONE };
    s = dgSummarize(v3, f3, 2);
    chk("всё в норме", s.worstVerdict == DG_OK);
    printf("       %s\n", s.conclusion);
  }

  printf("\n11) Вырожденные входы\n");
  {
    chk("нулевая концентрация -> NAN", !isfinite(rlExpectedPh(0.0f, 0.68f)));
    chk("отрицательная -> NAN", !isfinite(rlExpectedPh(-1.0f, 0.68f)));
    chk("нулевая gamma заменяется", isfinite(rlExpectedPh(0.5f, 0.0f)));
    rlReset(9, 0.500f);
    chk("абсурдная концентрация отвергнута", !rlAddTitration(0, 99.0f, 0.005f, 0.4f, "X", nullptr));
    chk("NAN отвергнут", !rlAddTitration(0, NAN, 0.005f, 0.4f, "X", nullptr));
    PhDiagResult d = dgAnalyzePh(NAN, 98.0f, 12.0f, 1.0f, 0.2f, 0.0f);
    chk("нет данных -> UNKNOWN", d.verdict == DG_UNKNOWN);
    EcDiagResult e = dgAnalyzeEc(NAN, 12.0f, 111.8f, 111.8f, 50.0f, 1.0f);
    chk("EC без данных -> UNKNOWN", e.verdict == DG_UNKNOWN);
  }

  printf("\n=== ИТОГО: %s (провалов %d) ===\n",
         fails ? "ЕСТЬ ПРОВАЛЫ" : "ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ", fails);
  return fails ? 1 : 0;
}
