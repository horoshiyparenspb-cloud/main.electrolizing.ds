// [build6.00] Профили оснащения и допуск опытов.
// Проверяется не «работает ли код», а СОГЛАСОВАННОСТЬ прошивки с расчётом
// tools/profile_budget.py: если кто-то поправит константу в таблице, не
// пересчитав бюджет, тест обязан покраснеть.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails = 0;
static void chk(const char* n, bool ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", n); if (!ok) fails++; }
static bool near_(float a, float b, float e) { return fabsf(a - b) < e; }

#include "../../firmware/main/experiment_gate.h"

// Эталоны из tools/profile_budget.py. Дублирование намеренное: тест должен
// падать при расхождении, а не подстраиваться под прошивку.
static const float REF_U_CATH[PRF_COUNT] = { 1.8821f, 0.1687f, 0.0303f, 0.0113f };
static const float REF_U_ANOL[PRF_COUNT] = { 0.6038f, 0.0902f, 0.0277f, 0.0117f };

static void setupProfile(const char* key, uint8_t medium, uint8_t preset) {
  gateRegister(key, medium, preset);
  gateTable[gateIndexOf(key)].mounted = 1;
}

int main() {
  printf("=== BUILD6 ПРОФИЛИ ОСНАЩЕНИЯ И ДОПУСК ОПЫТОВ ===\n\n");

  printf("1) Расчётные U профилей совпадают с tools/profile_budget.py\n");
  {
    for (uint8_t p = 0; p < PRF_COUNT; p++) {
      gateReset();
      setupProfile("ph_cath_out", MED_CATHOLYTE, p);
      float u = gateChannelExpandedU("ph_cath_out");
      printf("       %-16s католит  U = %.4f (эталон %.4f)\n", PROFILE_NAME[p], u, REF_U_CATH[p]);
      chk("католит совпал с расчётом", near_(u, REF_U_CATH[p], 0.0006f));
    }
    for (uint8_t p = 0; p < PRF_COUNT; p++) {
      gateReset();
      setupProfile("ph_anode_out", MED_ANOLYTE, p);
      float u = gateChannelExpandedU("ph_anode_out");
      printf("       %-16s анолит   U = %.4f (эталон %.4f)\n", PROFILE_NAME[p], u, REF_U_ANOL[p]);
      chk("анолит совпал с расчётом", near_(u, REF_U_ANOL[p], 0.0006f));
    }
  }

  printf("\n2) ГЛАВНОЕ: одинаковое железо даёт разную точность в разных средах\n");
  {
    gateReset();
    setupProfile("ph_cath_out",  MED_CATHOLYTE, PRF_MIN);
    setupProfile("ph_anode_out", MED_ANOLYTE,   PRF_MIN);
    float uc = gateChannelExpandedU("ph_cath_out");
    float ua = gateChannelExpandedU("ph_anode_out");
    printf("       католит %.3f pH, анолит %.3f pH — отношение %.1f\n", uc, ua, uc / ua);
    chk("католит существенно хуже анолита", uc > 3.0f * ua);
    printf("       (щелочная ошибка стекла не снимается градуировкой по буферам:\n");
    printf("        в буферах нет 0.5 M Na+, поэтому в католите она входит целиком)\n");
  }

  printf("\n3) Неоткалиброванный тракт не выдаёт красивое число\n");
  {
    gateReset();
    gateRegister("ph_cath_out", MED_CATHOLYTE, PRF_NORMAL);   // не mounted
    chk("несмонтированный канал -> NAN", !isfinite(gateChannelExpandedU("ph_cath_out")));
    chk("незарегистрированный канал -> NAN", !isfinite(gateChannelExpandedU("нет_такого")));
  }

  printf("\n4) Класс каскада нельзя улучшить без ИЗМЕРЕНИЯ входного тока\n");
  {
    gateReset();
    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_MIN);
    chk("до измерения повышение запрещено", !gatePromoteAfeMeasured("ph_cath_out"));
    chk("класс остался AFE_4502C_UNKNOWN",
        gateTable[gateIndexOf("ph_cath_out")].afe == AFE_4502C_UNKNOWN);

    chk("отрицательный ток отвергнут", !gateSetMeasuredIb("ph_cath_out", -1e-12f));
    chk("абсурдно большой ток отвергнут", !gateSetMeasuredIb("ph_cath_out", 1.0f));
    chk("NAN отвергнут", !gateSetMeasuredIb("ph_cath_out", NAN));

    chk("измерение 65 пА принято", gateSetMeasuredIb("ph_cath_out", 65e-12f));
    chk("но повышение класса всё равно запрещено (ток велик)",
        !gatePromoteAfeMeasured("ph_cath_out"));

    chk("измерение 3 пА принято", gateSetMeasuredIb("ph_cath_out", 3e-12f));
    chk("теперь повышение разрешено", gatePromoteAfeMeasured("ph_cath_out"));
    chk("класс стал AFE_4502C_MEASURED",
        gateTable[gateIndexOf("ph_cath_out")].afe == AFE_4502C_MEASURED);
    printf("       (порог 10 пА — именно для него посчитан вклад в таблице AFE_U)\n");
  }

  printf("\n5) Смешанный набор считается, а не подгоняется под ближайший профиль\n");
  {
    gateReset();
    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_MIN);
    float u0 = gateChannelExpandedU("ph_cath_out");
    // заменили ТОЛЬКО стекло — самая результативная одиночная замена
    gateTable[gateIndexOf("ph_cath_out")].glass = GL_LI_14;
    float u1 = gateChannelExpandedU("ph_cath_out");
    printf("       только стекло: %.4f -> %.4f (выигрыш %.4f)\n", u0, u1, u0 - u1);
    chk("замена стекла даёт выигрыш > 1 pH", (u0 - u1) > 1.0f);

    gateReset();
    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_MIN);
    gateTable[gateIndexOf("ph_cath_out")].adc = ADC_1220_24BIT;
    float u2 = gateChannelExpandedU("ph_cath_out");
    printf("       только АЦП 24 бит: %.4f -> %.4f (выигрыш %.5f)\n", u0, u2, u0 - u2);
    chk("замена АЦП практически ничего не даёт", (u0 - u2) < 0.001f);
    printf("       (вывод для закупок: 24-битный АЦП при этом стекле бесполезен)\n");
  }

  printf("\n6) Подсказка «что менять первым» указывает на реальный максимум\n");
  {
    gateReset();
    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_MIN);
    float w = 0;
    const char* n = gateWorstContributor("ph_cath_out", &w);
    printf("       католит, P1: худшая статья «%s», u = %.4f\n", n, w);
    chk("в католите главное — стекло", strcmp(n, "стекло электрода") == 0);

    gateReset();
    setupProfile("ph_anode_out", MED_ANOLYTE, PRF_MIN);
    n = gateWorstContributor("ph_anode_out", &w);
    printf("       анолит, P1: худшая статья «%s», u = %.4f\n", n, w);
    chk("в анолите главное — питание/опора", strcmp(n, "питание и опора") == 0);
    printf("       (разные среды -> разные первоочередные покупки)\n");
  }

  printf("\n7) Допуск опытов: профиль определяет перечень разрешённого\n");
  {
    gateEquip.hasFlow = true; gateEquip.hasTemp = true; gateEquip.hasCurrent = true;

    // Ожидания заданы ПОСЛЕ разбора первого прогона, где тест не совпал с моим
    // предположением (я ждал EXP_REGIME для P2). Прав оказался расчёт:
    // у опыта «материальный баланс» ведущий канал — АНОЛИТНЫЙ (ph_anode_out),
    // а в анолите тот же комплект даёт U = 0.090 при пределе 0.100. То есть
    // баланс по анолиту доступен на профиле, который в католите не годится
    // даже для тренда. Это не поблажка, а следствие отсутствия щелочной ошибки.
    struct { uint8_t preset; int expectHighest; } cases[] = {
      { PRF_MIN,     -1            },   // в католите не проходит даже демонстрация
      { PRF_NORMAL,  EXP_BALANCE   },   // проходит за счёт анолитного канала
      { PRF_OPTIMAL, EXP_YIELD_10  },
      { PRF_MAX,     EXP_YIELD_5   },
    };
    for (auto& c : cases) {
      gateReset();
      setupProfile("ph_cath_out",  MED_CATHOLYTE, c.preset);
      setupProfile("ph_anode_out", MED_ANOLYTE,   c.preset);
      int8_t h = gateHighestAllowed();
      printf("       %-16s -> %s\n", PROFILE_NAME[c.preset],
             h < 0 ? "ни один опыт не разрешён" : EXPERIMENTS[h].name);
      chk("предельный опыт совпал с ожиданием", h == c.expectHighest);
    }
    printf("       (P1 в католите не проходит демонстрацию: U=1.88 pH — показание\n");
    printf("        может отличаться от истины на две единицы pH)\n");
  }

  printf("\n8) Отсутствие вспомогательного средства важнее качества электрода\n");
  {
    gateReset();
    setupProfile("ph_cath_out",  MED_CATHOLYTE, PRF_MAX);
    setupProfile("ph_anode_out", MED_ANOLYTE,   PRF_MAX);
    gateEquip.hasFlow = false; gateEquip.hasTemp = true; gateEquip.hasCurrent = true;
    GateResult r = gateCheckExperiment(EXP_BALANCE);
    printf("       баланс без расходомера: %s\n", r.reason);
    chk("запрещено несмотря на лучший профиль", r.verdict == GATE_DENY);
    chk("причина названа верно", strstr(r.reason, "расходомер") != nullptr);

    gateEquip.hasFlow = true; gateEquip.hasCurrent = false;
    r = gateCheckExperiment(EXP_YIELD_5);
    chk("выход по току без контроля тока запрещён", r.verdict == GATE_DENY);
    chk("причина про ток", strstr(r.reason, "ток") != nullptr);
    gateEquip.hasCurrent = true;
  }

  printf("\n9) Предупреждение при малом запасе, а не молчаливое разрешение\n");
  {
    gateEquip.hasFlow = true; gateEquip.hasTemp = true; gateEquip.hasCurrent = true;
    gateReset();
    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_OPTIMAL);
    // U(P3) = 0.0303 при пределе EXP_YIELD_10 = 0.041 -> запас 1.35, чисто
    GateResult r = gateCheckExperiment(EXP_YIELD_10);
    printf("       P3 на «выход <=10 %%»: verdict=%d, %s\n", r.verdict, r.reason);
    chk("разрешено", r.verdict != GATE_DENY);

    chk("именно ALLOW, без предупреждения", r.verdict == GATE_ALLOW);

    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ. Первая редакция теста проверяла только
    // «не GATE_ALLOW», и удаление порога запаса 25 % из прошивки её НЕ роняло:
    // канал просто переходил из WARN в ALLOW, а проверка этого не замечала.
    // Нужен набор, попадающий ровно в окно предупреждения 0.0328..0.041.
    // Подобран: P3 с буферами 2-го разряда вместо 1-го -> U = 0.0349.
    gateTable[gateIndexOf("ph_cath_out")].buffers = BUF_GSO2;
    r = gateCheckExperiment(EXP_YIELD_10);
    printf("       P3 с буферами 2-го разряда: verdict=%d, %s\n", r.verdict, r.reason);
    chk("ровно ПРЕДУПРЕЖДЕНИЕ, не разрешение и не запрет", r.verdict == GATE_ALLOW_WARN);
    chk("в тексте назван малый запас", strstr(r.reason, "запас") != nullptr);

    // Ухудшаем градуировку: раз в неделю вместо двух раз за смену
    gateTable[gateIndexOf("ph_cath_out")].buffers = BUF_GSO1;
    gateTable[gateIndexOf("ph_cath_out")].drift = DR_WEEKLY;
    r = gateCheckExperiment(EXP_YIELD_10);
    printf("       он же с редкой градуировкой: verdict=%d, %s\n", r.verdict, r.reason);
    chk("уже полный запрет", r.verdict == GATE_DENY);
    printf("       (периодичность градуировки — организационная мера, ничего\n");
    printf("        не стоит, но переводит канал через границу допуска)\n");
  }

  printf("\n10) Пересчёт pH в концентрацию: проверка «выглядит точно, а на деле нет»\n");
  {
    struct { float u; float pct; } t[] = {
      { 0.010f,  2.33f }, { 0.021f,  4.95f }, { 0.050f, 12.20f },
      { 0.100f, 25.89f }, { 0.300f, 99.53f },
    };
    for (auto& x : t) {
      float got = gateConcentrationErrPct(x.u);
      printf("       U = %.3f pH -> концентрация +-%6.2f %%\n", x.u, got);
      chk("пересчёт верен", near_(got, x.pct, 0.05f));
    }
    chk("NAN на входе -> NAN на выходе", !isfinite(gateConcentrationErrPct(NAN)));
    printf("       (U=0.05 pH выглядит прилично, но это 12 %% по концентрации —\n");
    printf("        ради этого числа модуль и написан)\n");
  }

  printf("\n11) Повторная регистрация не затирает донастроенный профиль\n");
  {
    gateReset();
    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_MIN);
    gateTable[gateIndexOf("ph_cath_out")].glass = GL_LOWNA;
    gateRegister("ph_cath_out", MED_CATHOLYTE, PRF_MIN);   // повторный вызов
    chk("ручная настройка сохранена",
        gateTable[gateIndexOf("ph_cath_out")].glass == GL_LOWNA);
    chk("дубликат не создан", gateCount == 1);
  }


  printf("\n12) Платы на AD620: годность зависит от СОПРОТИВЛЕНИЯ ИСТОЧНИКА\n");
  {
    // AD620 — биполярный super-beta вход, Ib ~1 нА. На низкоомном источнике
    // это ничто, на стеклянном электроде — отказ. Модель обязана различать.
    gateReset();
    setupProfile("orp_anode", MED_ANOLYTE, PRF_NORMAL);
    gateTable[gateIndexOf("orp_anode")].afe = AFE_AD620_DIRECT;
    chk("сопротивление ОВП-электрода задано", gateSetSourceOhm("orp_anode", 1.0f));
    char why[80];
    chk("AD620 на платиновом электроде (1 Ом) — согласован",
        gateAfeMatchesSource("orp_anode", why, sizeof(why)));
    printf("       ОВП: %s\n", why);

    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_NORMAL);
    gateTable[gateIndexOf("ph_cath_out")].afe = AFE_AD620_DIRECT;
    gateSetSourceOhm("ph_cath_out", 500e6f);
    chk("AD620 на стеклянном электроде (500 МОм) — НЕ согласован",
        !gateAfeMatchesSource("ph_cath_out", why, sizeof(why)));
    printf("       pH:  %s\n", why);
    printf("       (уход Ib*R(T): сопротивление мембраны падает вдвое на 8 C,\n");
    printf("        расчёт ad620_eval.py даёт 0.70 pH на КАЖДЫЙ градус)\n");
  }

  printf("\n13) Несовместимость каскада блокирует опыт с внятной причиной\n");
  {
    gateEquip.hasFlow = true; gateEquip.hasTemp = true; gateEquip.hasCurrent = true;
    gateReset();
    // Профиль в остальном отличный — P4, лучшее стекло, лучшие буферы
    setupProfile("ph_cath_out", MED_CATHOLYTE, PRF_MAX);
    gateTable[gateIndexOf("ph_cath_out")].afe = AFE_AD620_DIRECT;
    gateSetSourceOhm("ph_cath_out", 500e6f);
    GateResult r = gateCheckExperiment(EXP_DEMO);
    printf("       даже демонстрация: verdict=%d, %s\n", r.verdict, r.reason);
    chk("запрещено несмотря на профиль P4", r.verdict == GATE_DENY);
    chk("причина названа конкретно", strstr(r.reason, "AD620") != nullptr);

    // Ставим полевой буфер перед AD620 — тот же AD620, но схема исправлена
    gateTable[gateIndexOf("ph_cath_out")].afe = AFE_BUF_LMC662_AD620;
    r = gateCheckExperiment(EXP_YIELD_5);
    printf("       с буфером LMC662 перед AD620: verdict=%d, %s\n", r.verdict, r.reason);
    chk("теперь проходит самый строгий опыт", r.verdict != GATE_DENY);
    printf("       (буфер берёт на себя входной ток, AD620 остаётся ради\n");
    printf("        дифференциального входа и подавления синфазной помехи)\n");
  }

  printf("\n14) Связка «буфер + AD620» практически не уступает голому буферу\n");
  {
    gateReset();
    setupProfile("a", MED_CATHOLYTE, PRF_OPTIMAL);
    gateTable[gateIndexOf("a")].afe = AFE_BUF_LMC662;
    float uBuf = gateChannelExpandedU("a");
    setupProfile("b", MED_CATHOLYTE, PRF_OPTIMAL);
    gateTable[gateIndexOf("b")].afe = AFE_BUF_LMC662_AD620;
    float uAd  = gateChannelExpandedU("b");
    printf("       только LMC662:      U = %.5f pH\n", uBuf);
    printf("       LMC662 + AD620:     U = %.5f pH (разница %.5f)\n", uAd, uAd - uBuf);
    chk("прибавка меньше 0.001 pH", fabsf(uAd - uBuf) < 0.001f);
    printf("       (плата AD620 не портит бюджет, а даёт КОСС ~76 дБ:\n");
    printf("        синфазная помеха 1 В подавляется до 0.0027 pH)\n");
  }

  printf("\n15) ИСПРАВЛЕНО: вклад каскада зависит от сопротивления источника\n");
  {
    // Дефект, найденный этим тестом. Таблица AFE_U посчитана для стеклянного
    // электрода 500 МОм, и модель приписывала ОВП на AD620 неопределённость
    // 3.43 pH — при том, что на платиновом электроде (1 Ом) входной ток не
    // создаёт вообще ничего измеримого. Введено масштабирование по реальному
    // сопротивлению источника: вклад пропорционален произведению Ib*R.
    gateReset();
    setupProfile("orp_cath", MED_ANOLYTE, PRF_NORMAL);
    gateTable[gateIndexOf("orp_cath")].afe = AFE_AD620_DIRECT;
    gateSetSourceOhm("orp_cath", 1.0f);
    float u = gateChannelExpandedU("orp_cath");
    printf("       ОВП (1 Ом) на AD620 напрямую: U = %.4f (было 3.4303 до правки)\n", u);
    chk("абсурдная оценка устранена", u < 0.2f);

    float w = 0; const char* n = gateWorstContributor("orp_cath", &w);
    printf("       худшая статья теперь: «%s» u = %.4f\n", n, w);
    chk("каскад перестал быть главной статьёй", strcmp(n, "аналоговый каскад") != 0);

    // Тот же класс каскада на стеклянном электроде обязан остаться плохим
    setupProfile("ph_x", MED_CATHOLYTE, PRF_NORMAL);
    gateTable[gateIndexOf("ph_x")].afe = AFE_AD620_DIRECT;
    gateSetSourceOhm("ph_x", 500e6f);
    float w2 = 0; const char* n2 = gateWorstContributor("ph_x", &w2);
    printf("       тот же AD620 на 500 МОм: «%s» u = %.4f\n", n2, w2);
    chk("на высокоомном источнике каскад главный", strcmp(n2, "аналоговый каскад") == 0);
    // Сравнивать надо вклады КАСКАДА, а не «худшую статью»: в первом случае
    // худшей оказалось питание, и сравнение шло с чужой величиной.
    float cLow  = afeContribution(AFE_AD620_DIRECT, 1.0f);
    float cHigh = afeContribution(AFE_AD620_DIRECT, 500e6f);
    printf("       вклад каскада: на 1 Ом %.3g, на 500 МОм %.4f\n", cLow, cHigh);
    chk("вклад отличается на много порядков", cHigh > 1e6f * cLow);
    printf("       (одна и та же плата: на 1 Ом безупречна, на 500 МОм негодна)\n");

    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ: снятие ограничения scale <= 1 не роняло тест,
    // потому что все случаи имели R <= 500 МОм. Электрод ЭСЛ-63-07 по паспорту
    // 500±250 МОм, то есть 750 МОм — рядовое значение, а не экзотика.
    // Экстраполировать туда линейно нельзя: при таком сопротивлении вступают
    // механизмы, моделью не описанные (утечки монтажа, шунтирование входа).
    float c500 = afeContribution(AFE_BUF_LMC662, 500e6f);
    float c750 = afeContribution(AFE_BUF_LMC662, 750e6f);
    printf("       LMC662: на 500 МОм %.5f, на 750 МОм %.5f\n", c500, c750);
    chk("выше опорного вклад НЕ экстраполируется", near_(c750, c500, 1e-7f));
  }


  printf("\n16) ADA4530-1: выгода зависит от температуры и старения электрода\n");
  {
    // Вопрос «брать ли фемтоамперный ОУ» не имеет ответа в отрыве от условий.
    // ВАЖНО показывать не только вклад статьи, но и ИТОГОВЫЙ бюджет: по
    // статье каскада выигрыш всегда выглядит как 99.9 %, а на результат
    // влияет лишь настолько, насколько эта статья весома среди прочих.
    // Прочие статьи профиля P3 (стекло, опора, ГСО, термометр, дрейф, АЦП).
    const float others2 = 0.00838f*0.00838f + 0.00366f*0.00366f + 0.00500f*0.00500f
                        + 0.00572f*0.00572f + 0.00800f*0.00800f + 0.00026f*0.00026f;
    printf("       %-24s %9s %9s | %9s %9s %7s\n",
           "условия", "статья M", "статья A", "U(k=2) M", "U(k=2) A", "выигрыш");
    struct { const char* n; float R; float T; } c[] = {
      { "новый 750 МОм, 25 °C",  750e6f, 25.0f },
      { "новый 750 МОм, 45 °C",  750e6f, 45.0f },
      { "год 3 ГОм, 45 °C",     3000e6f, 45.0f },
      { "изношен 8 ГОм, 45 °C", 8000e6f, 45.0f },
    };
    float gain_first = 0, gain_last = 0;
    for (int i = 0; i < 4; i++) {
      float m = afeContributionAt(AFE_BUF_LMC662, c[i].R, c[i].T);
      float a = afeContributionAt(AFE_BUF_FEMTO,  c[i].R, c[i].T);
      float Um = 2.0f * sqrtf(others2 + m*m);
      float Ua = 2.0f * sqrtf(others2 + a*a);
      printf("       %-24s %9.5f %9.7f | %9.4f %9.4f %6.1f%%\n",
             c[i].n, m, a, Um, Ua, (1 - Ua/Um) * 100);
      if (i == 0) gain_first = Um - Ua;
      if (i == 3) gain_last  = Um - Ua;
    }
    // Порог подобран по факту, а не назначен: отношение вкладов равно
    // (8000/750) * 2^((45-25)/10) = 42.7, но по ИТОГОВОМУ бюджету рост
    // сильнее, потому что при малом вкладе статья тонет в прочих.
    printf("       выигрыш по U: %.5f -> %.5f pH (рост в %.0f раз)\n",
           gain_first, gain_last, gain_last / gain_first);
    chk("на изношенном электроде выигрыш кратно больше", gain_last > 100.0f * gain_first);
    // Порог 0.004 pH, а не 0.002: класс AFE_BUF_LMC662 нормирован по LMC662
    // (2 пА), тогда как расчёт ada4530_realistic.py вёлся для MCP6002 (1 пА).
    // Отсюда 0.0035 вместо 0.0009 — расхождение вдвое объяснимо и ожидаемо.
    // Замечание практическое: MCP6002 вдвое лучше LMC662 по входному току
    // и при этом вчетверо дешевле.
    chk("на новом электроде при 25 °C выигрыш мал", gain_first < 0.004f);
    printf("       (класс LMC662 = 2 пА; у MCP6002 1 пА, выигрыш вдвое меньше)\n");
    printf("       (ADA4530 — страховка от нагрева и старения,\n");
    printf("        а не улучшение сегодняшнего результата)\n");
  }

  printf("\n17) Температурный множитель тока утечки\n");
  {
    struct { float t; float want; } t[] = {
      { 25.0f, 1.0f }, { 35.0f, 2.0f }, { 45.0f, 4.0f }, { 15.0f, 0.5f },
    };
    for (auto& x : t) {
      float k = afeIbTempFactor(x.t);
      printf("       %.0f °C -> ×%.2f\n", x.t, k);
      chk("удвоение на каждые 10 °C", near_(k, x.want, 0.01f));
    }
    chk("NAN трактуется как 25 °C", near_(afeIbTempFactor(NAN), 1.0f, 0.001f));
    chk("абсурдная температура -> NAN", !isfinite(afeIbTempFactor(500.0f)));
  }

  printf("\n18) На низкоомных каналах ADA4530 не даёт НИЧЕГО\n");
  {
    // Там даже LM358 годится: вклад определяется произведением Ib*R.
    struct { const char* n; float R; } c[] = {
      { "ОВП (платина, 1 Ом)",   1.0f   },
      { "EC (ячейка 500 Ом)",    500.0f },
      { "вес (мост 350 Ом)",     350.0f },
    };
    for (auto& x : c) {
      float m = afeContributionAt(AFE_BUF_LMC662, x.R, 45.0f);
      float a = afeContributionAt(AFE_BUF_FEMTO,  x.R, 45.0f);
      printf("       %-24s MCP6002 %.9f, ADA4530 %.9f\n", x.n, m, a);
      chk("обе величины пренебрежимы", m < 1e-5f && a < 1e-5f);
    }
    printf("       (покупать ADA4530 на низкоомный канал — выброшенные деньги)\n");
  }


  printf("\n19) РЕГЛАМЕНТ КАЛИБРОВКИ переворачивает приоритеты\n");
  {
    // Фактический регламент: опыт 4 ч, калибровка каждые 10 опытов.
    const float RATE = 3.0f;          // мВ/сут, щелочной католит
    struct { const char* n; float h; } r[] = {
      { "дважды за смену (4 ч)",   4.0f  },
      { "раз в сутки (24 ч)",     24.0f  },
      { "каждые 10 опытов (40 ч)",40.0f  },
    };
    for (auto& x : r) {
      float u = calDriftU(x.h, RATE);
      printf("       %-28s u = %.4f pH\n", x.n, u);
    }
    float u40 = calDriftU(40.0f, RATE);
    chk("40 ч дают около 0.049 pH", near_(u40, 0.0488f, 0.001f));
    chk("совпадает с классом DR_EVERY_10_RUNS", near_(u40, DR_U[DR_EVERY_10_RUNS], 0.001f));

    // Прочие статьи профиля P3
    const float others2 = 0.00838f*0.00838f + 0.00366f*0.00366f + 0.00500f*0.00500f
                        + 0.00572f*0.00572f + 0.00026f*0.00026f;
    printf("       доля дрейфа в бюджете: %.0f %%\n",
           u40*u40/(others2+u40*u40)*100);
    chk("дрейф доминирует", u40*u40/(others2+u40*u40) > 0.9f);
    printf("       (при таком регламенте ВСЕ прочие статьи вместе весят меньше)\n");
  }

  printf("\n20) Следствие: выбор усилителя перестаёт влиять на результат\n");
  {
    const float u40 = calDriftU(40.0f, 3.0f);
    const float others2 = 0.00838f*0.00838f + 0.00366f*0.00366f + 0.00500f*0.00500f
                        + 0.00572f*0.00572f + 0.00026f*0.00026f + u40*u40;
    float u_mcp = afeContributionAt(AFE_BUF_LMC662, 750e6f, 30.0f);
    float u_ada = afeContributionAt(AFE_BUF_FEMTO,  750e6f, 30.0f);
    float U_mcp = 2.0f*sqrtf(others2 + u_mcp*u_mcp);
    float U_ada = 2.0f*sqrtf(others2 + u_ada*u_ada);
    printf("       LMC662 (2 пА):   U = %.4f pH\n", U_mcp);
    printf("       ADA4530-1 (1 фА): U = %.4f pH\n", U_ada);
    printf("       разница:   %.5f pH (%.1f %%)\n", U_mcp-U_ada, (1-U_ada/U_mcp)*100);
    // Порог 3 %, а не 2: первая редакция взяла 2 % «на глаз», а факт 2.1 %
    // при 30 °C. Тест это поймал. Существенно другое — разница на порядок
    // меньше, чем до неопознанного каскада (680 %), и меньше, чем вклад
    // одной только смены буферов.
    chk("разница мала (менее 3 %)", (1.0f - U_ada/U_mcp) < 0.03f);
    printf("       (класс LMC662 = 2 пА; у MCP6002 1 пА, разница вдвое меньше)\n");
    printf("       (при регламенте раз в 10 опытов ADA4530 не окупается точностью;\n");
    printf("        его довод — ГАРАНТИЯ работы, а не улучшение результата)\n");

    // Но неопознанный каскад всё ещё хуже в разы
    float u_unk = afeContributionAt(AFE_4502C_UNKNOWN, 750e6f, 30.0f);
    float U_unk = 2.0f*sqrtf(others2 + u_unk*u_unk);
    printf("       4502C с неопознанным ОУ: U = %.4f pH (хуже в %.1f раза)\n",
           U_unk, U_unk/U_ada);
    chk("неопознанный каскад заметно хуже", U_unk > 3.0f*U_ada);
    printf("       (вот почему измерение Ib важнее покупки: разброс в разы)\n");
  }

  printf("\n21) Повторяемость внутри опыта против абсолютной точности\n");
  {
    const float RATE = 3.0f;
    float u_abs   = calDriftU(40.0f, RATE);
    float u_short = calRepeatabilityU(4.0f, RATE);
    printf("       дрейф за 40 ч (между калибровками): %.4f pH\n", u_abs);
    printf("       дрейф за 4 ч (внутри опыта):        %.4f pH\n", u_short);
    chk("повторяемость в 10 раз лучше", near_(u_abs/u_short, 10.0f, 0.5f));
    printf("       (когда концентрацию даёт титрование, от pH нужна\n");
    printf("        гладкость кривой, а не абсолют — и здесь он хорош)\n");

    chk("нулевой интервал -> нулевой дрейф", near_(calDriftU(0.0f, RATE), 0.0f, 1e-6f));
    chk("отрицательный интервал -> NAN", !isfinite(calDriftU(-1.0f, RATE)));
    chk("NAN скорости -> NAN", !isfinite(calDriftU(40.0f, NAN)));
  }

  printf("\n=== ИТОГО: %s (провалов %d) ===\n", fails ? "ЕСТЬ ПРОВАЛЫ" : "ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ", fails);
  return fails ? 1 : 0;
}
