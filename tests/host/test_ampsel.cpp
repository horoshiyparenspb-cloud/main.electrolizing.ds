// [build6.00] Выбор усилителя в настройках перед градуировкой и тестами.
// Главное, что проверяется: градуировка канала с насыщенным каскадом должна
// БЛОКИРОВАТЬСЯ. Формально она проходит (два буфера дают две точки у рельсы,
// slope и offset вычисляются), и канал начинает выдавать правдоподобные
// числа, не имеющие отношения к пробе.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails = 0;
static void chk(const char* n, bool ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", n); if (!ok) fails++; }
static bool near_(float a, float b, float e) { return fabsf(a - b) < e; }

#include "../../firmware/main/afe_registry.h"

// Сопротивления реальных электродов, худший край разброса
static const float R_ESK10603 =  80e6f;   // 10..80 МОм
static const float R_ESL6307  = 750e6f;   // 500±250 МОм
static const float R_ELIS112  = 200e6f;   // 50..200 МОм
static const float R_ERP101   =   1.0f;   // платина, <1 Ом

int main() {
  printf("=== BUILD6 ВЫБОР УСИЛИТЕЛЯ ПЕРЕД ГРАДУИРОВКОЙ ===\n\n");

  printf("1) Каталог адресуется ИМЕНЕМ, а не индексом\n");
  {
    chk("LM358 найден", ampIndexOf("lm358") < AMP_CATALOG_COUNT);
    chk("AD620 найден", ampIndexOf("ad620_direct") < AMP_CATALOG_COUNT);
    chk("MCP6002 найден", ampIndexOf("mcp6002") < AMP_CATALOG_COUNT);
    chk("несуществующий не найден", ampIndexOf("нет_такого") == AMP_CATALOG_COUNT);
    chk("nullptr не роняет", ampIndexOf(nullptr) == AMP_CATALOG_COUNT);
    printf("       (в NVS хранится строка: вставка типа в середину каталога\n");
    printf("        не переназначит усилители уже настроенным каналам)\n");
  }

  printf("\n2) ГЛАВНОЕ: LM358 на pH-электроде — насыщение, а не «неточно»\n");
  {
    struct { const char* n; float R; uint8_t want; } t[] = {
      { "ЭСК-10603/7  80 МОм", R_ESK10603, FIT_SATURATED },
      { "ЭЛИС-112Na  200 МОм", R_ELIS112,  FIT_SATURATED },
      { "ЭСЛ-63-07   750 МОм", R_ESL6307,  FIT_SATURATED },
      { "ЭРП-101 ОВП   1 Ом",  R_ERP101,   FIT_OK        },
    };
    for (auto& x : t) {
      AfeFitResult r = afeCheckFit("lm358", x.R);
      printf("       %-22s -> %s\n", x.n, AFE_FIT_NAME[r.fit]);
      chk("вердикт совпал", r.fit == x.want);
    }
    AfeFitResult r = afeCheckFit("lm358", R_ESK10603);
    printf("       причина: %s\n", r.reason);
    chk("в причине указан запас выхода", strstr(r.reason, "запас") != nullptr);
    printf("       (расчёт lm358_limits.py: предел источника 22 МОм при Ib 45 нА,\n");
    printf("        самый низкоомный pH-электрод имеет 80 МОм в худшем случае)\n");
  }

  printf("\n3) Насыщение проверяется по ХУДШЕМУ току, а не типовому\n");
  {
    // LM358: typ 45 нА, max 250 нА. При 10 МОм типовой ток даёт 0.45 В
    // (в запасе 1.0 В), а предельный — 2.5 В (насыщение).
    AfeFitResult r = afeCheckFit("lm358", 10e6f);
    printf("       LM358 на 10 МОм: %s\n", AFE_FIT_NAME[r.fit]);
    printf("       смещение по типовому току: %.3f В\n", r.offsetV);
    chk("забраковано по худшему экземпляру", r.fit == FIT_SATURATED);
    printf("       (разброс Ib между экземплярами пятикратный; рассчитывать\n");
    printf("        на удачный экземпляр — значит получить неработающий канал)\n");
  }

  printf("\n4) Разделение трёх величин: смещение, уход, насыщение\n");
  {
    AfeFitResult r = afeCheckFit("mcp6002", R_ESL6307);
    printf("       MCP6002 на 750 МОм:\n");
    printf("         смещение Ib*R      = %.1f мВ (снимается градуировкой)\n", r.offsetV * 1000);
    printf("         в единицах pH      = %.4f\n", r.offsetPh);
    printf("         уход на градус     = %.5f pH/°C (НЕ снимается ничем)\n", r.driftPhPerC);
    chk("смещение посчитано", near_(r.offsetV, 1e-12f * R_ESL6307, 1e-6f));
    chk("уход много меньше смещения", r.driftPhPerC < r.offsetPh * 0.1f);
    chk("вердикт — пригоден", r.fit == FIT_OK);

    // Тот же электрод, но AD620: смещение в 1000 раз больше
    AfeFitResult a = afeCheckFit("ad620_direct", R_ESL6307);
    printf("       AD620 напрямую на 750 МОм: %s\n", AFE_FIT_NAME[a.fit]);
    printf("         уход на градус = %.3f pH/°C\n", a.driftPhPerC);
    chk("AD620 напрямую забракован", a.fit != FIT_OK);
  }

  printf("\n5) Градуировка блокируется, пока усилитель не выбран\n");
  {
    afeBindReset();
    afeBindRegister("ph_cath_out", R_ESL6307);
    char why[160];
    chk("без выбора типа градуировка запрещена",
        !afeCalibrationAllowed("ph_cath_out", why, sizeof(why)));
    printf("       %s\n", why);
    chk("причина названа", strstr(why, "не выбран") != nullptr);
    printf("       (молчаливый выбор типа по умолчанию — ровно та ошибка,\n");
    printf("        ради предотвращения которой модуль написан)\n");
  }

  printf("\n6) Градуировка с насыщенным каскадом запрещена НЕОТМЕНЯЕМО\n");
  {
    afeBindReset();
    afeBindRegister("ph_cath_out", R_ESL6307);
    chk("LM358 выбран", afeSelectAmp("ph_cath_out", "lm358"));
    chk("подтвердить насыщенный каскад НЕЛЬЗЯ", !afeConfirmSelection("ph_cath_out"));
    char why[160];
    chk("градуировка запрещена", !afeCalibrationAllowed("ph_cath_out", why, sizeof(why)));
    printf("       %s\n", why);
    printf("       (иначе два буфера дали бы две точки у рельсы, slope и offset\n");
    printf("        вычислились бы, и канал показывал бы правдоподобные числа)\n");

    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ: снятие проверки FIT_SATURATED не роняло тест,
    // потому что запрет всё равно срабатывал по «не подтверждено». Нужен
    // канал, УЖЕ подтверждённый на пригодном каскаде, у которого затем
    // сменился электрод на высокоомный. Ситуация рабочая: поставили ОВП-плату
    // на LM358, подтвердили, потом перевесили её на pH-электрод.
    afeBindReset();
    afeBindRegister("swap", R_ERP101);        // сначала низкоомный ОВП
    afeSelectAmp("swap", "lm358");
    chk("на ОВП подтверждено", afeConfirmSelection("swap"));
    afeBind[afeBindIndexOf("swap")].sourceOhm = R_ESL6307;   // сменили электрод
    chk("подтверждение осталось", afeBind[afeBindIndexOf("swap")].confirmed == 1);
    chk("но градуировка запрещена по НАСЫЩЕНИЮ",
        !afeCalibrationAllowed("swap", why, sizeof(why)));
    printf("       после смены электрода: %s\n", why);
    chk("причина именно про бессмысленность", strstr(why, "бессмысленна") != nullptr);
  }

  printf("\n7) Ограниченная пригодность — подтверждается, насыщение — нет\n");
  {
    afeBindReset();
    // TL072-подобный случай: работает, но уход велик. Возьмём ph4502c_unknown
    // (65 пА) на ЭСЛ-63-07 — не насыщение, но уход заметный.
    afeBindRegister("ph_a", R_ESL6307);
    afeSelectAmp("ph_a", "ph4502c_unknown");
    AfeFitResult r = afeCheckChannel("ph_a");
    printf("       PH-4502C (65 пА) на 750 МОм: %s, уход %.4f pH/°C\n",
           AFE_FIT_NAME[r.fit], r.driftPhPerC);
    chk("ограниченно пригоден", r.fit == FIT_MARGINAL);
    chk("оператор МОЖЕТ подтвердить компромисс", afeConfirmSelection("ph_a"));
    char why[160];
    chk("после подтверждения градуировка разрешена",
        afeCalibrationAllowed("ph_a", why, sizeof(why)));
    printf("       (осознанный компромисс на этапе наладки допустим;\n");
    printf("        согласиться с отсутствием сигнала невозможно)\n");
  }

  printf("\n8) Смена типа усилителя сбрасывает подтверждение\n");
  {
    afeBindReset();
    afeBindRegister("ph_b", R_ESL6307);
    afeSelectAmp("ph_b", "mcp6002");
    chk("подтверждено", afeConfirmSelection("ph_b"));
    chk("флаг стоит", afeBind[afeBindIndexOf("ph_b")].confirmed == 1);
    afeSelectAmp("ph_b", "lmc6001");
    chk("после смены типа подтверждение снято",
        afeBind[afeBindIndexOf("ph_b")].confirmed == 0);
    char why[160];
    chk("градуировка снова запрещена", !afeCalibrationAllowed("ph_b", why, sizeof(why)));
    printf("       %s\n", why);
    printf("       (оператор обязан увидеть новую оценку, а не унаследовать\n");
    printf("        согласие с предыдущим типом)\n");
  }

  printf("\n9) Подсказка выбора учитывает однополярное питание 5 В\n");
  {
    // TL072 и LF353 в каталоге помечены как непригодные для 5 В однополярных.
    const char* s1 = afeSuggestAmp(R_ESL6307, 1);
    printf("       для 750 МОм при питании 5 В: %s\n", s1 ? s1 : "нет варианта");
    chk("подсказка выдана", s1 != nullptr);
    uint8_t ai = ampIndexOf(s1);
    chk("предложенный работает от 5 В", AMP_CATALOG[ai].unipolar5V == 1);
    AfeFitResult r = afeCheckFit(s1, R_ESL6307);
    chk("предложенный пригоден", r.fit == FIT_OK);

    const char* s2 = afeSuggestAmp(R_ERP101, 1);
    printf("       для ОВП (1 Ом): %s\n", s2 ? s2 : "нет варианта");
    chk("для низкоомного тоже есть", s2 != nullptr);
    chk("для ОВП предложены ИМЕЮЩИЕСЯ платы, а не покупка",
        s2 && strcmp(s2, "lm358") == 0);

    // ИСПРАВЛЕНО ПОСЛЕ РАЗБОРА. Первая редакция предлагала для ОВП
    // ph4502c_unknown, а для pH — ada4530 (~4000 руб), игнорируя лежащие
    // рядом LM358 и MCP6002 за 50 руб. Формально верно (минимальный уход),
    // практически вредно. Введён порог значимости ухода: ниже него решает
    // доступность, а не третий знак.
    struct { float R; const char* want; const char* why; } sug[] = {
      { 1.0f,    "lm358",   "ОВП: имеющиеся платы годятся полностью" },
      { 80e6f,   "mcp6002", "ЭСК-10603: дешёвая замена в панельке"   },
      { 250e6f,  "mcp6002", "ЭСК-10614: она же"                      },
      { 500e6f,  "mcp6002", "ЭСЛ-63-07 номинал: она же"              },
    };
    for (auto& x : sug) {
      const char* g = afeSuggestAmp(x.R, 1);
      printf("       %8.0f МОм -> %-10s (%s)\n", x.R / 1e6f, g ? g : "нет", x.why);
      chk("подсказка практичная", g && strcmp(g, x.want) == 0);
    }

    // Граничный случай, оставленный намеренно: на худшем краю разброса
    // ЭСЛ-63-07 (750 МОм) уход MCP6002 составляет 0.00105 pH/°C — чуть выше
    // порога, и подсказка переключается на электрометрический ОУ. Это не
    // ошибка: 750 МОм и есть та граница, где дешёвое решение перестаёт
    // безусловно годиться. MCP6002 там остаётся ПРИГОДНЫМ, просто не лучшим.
    const char* g750 = afeSuggestAmp(750e6f, 1);
    printf("       %8.0f МОм -> %-10s (граница применимости дешёвого решения)\n",
           750.0f, g750 ? g750 : "нет");
    // Проверяется СВОЙСТВО, а не конкретное имя: при равной доступности
    // выбор между lmc6001 и ada4530 зависит от порядка записей в каталоге,
    // и закреплять здесь имя — значит завязать тест на порядок, который
    // разрешено менять. Существенно то, что предложен каскад с уходом ниже
    // порога, то есть дешёвый MCP6002 на этой границе уже не рекомендуется.
    chk("на 750 МОм предложен каскад с уходом ниже порога",
        g750 && afeCheckFit(g750, 750e6f).driftPhPerC < AFE_DRIFT_NEGLIGIBLE);
    chk("MCP6002 на этой границе уже не рекомендуется",
        g750 && strcmp(g750, "mcp6002") != 0);
    chk("но MCP6002 там всё равно ПРИГОДЕН",
        afeCheckFit("mcp6002", 750e6f).fit == FIT_OK);

    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ: удаление правила «при равном уходе берём
    // доступный» не роняло тест. Нужен случай, где несколько кандидатов
    // одинаково хороши по физике и решает ТОЛЬКО доступность. На 80 МОм ниже
    // порога значимости оказываются mcp6002 (supply 1), tlc2262 (1),
    // lmc662 (2), lmc6001 (3), ada4530 (3) — у всех уход считается нулевым.
    const char* g80 = afeSuggestAmp(80e6f, 1);
    uint8_t gi = ampIndexOf(g80);
    printf("       на 80 МОм кандидатов ниже порога несколько, выбран %s "
           "(доступность %u)\n", g80, (unsigned)AMP_CATALOG[gi].supply);
    chk("выбран самый доступный из равных", AMP_CATALOG[gi].supply <= 1);
    // Проверяем, что более совершенный, но менее доступный НЕ выбран
    chk("дорогой электрометрический не предложен", strcmp(g80, "lmc6001") != 0);
    chk("фемтоамперный не предложен", strcmp(g80, "ada4530") != 0);
    float dMcp = afeCheckFit("mcp6002", 80e6f).driftPhPerC;
    float dAda = afeCheckFit("ada4530", 80e6f).driftPhPerC;
    printf("       уход: mcp6002 %.6f, ada4530 %.6f — оба ниже порога %.4f\n",
           dMcp, dAda, AFE_DRIFT_NEGLIGIBLE);
    chk("оба действительно ниже порога значимости",
        dMcp < AFE_DRIFT_NEGLIGIBLE && dAda < AFE_DRIFT_NEGLIGIBLE);

    // ИНВАРИАНТ вместо проверки откатом. Удаление правила «при равном уходе
    // берём доступный» тест НЕ роняет, и это объяснимо: каталог упорядочен по
    // доступности, поэтому первый же кандидат с обнулённым уходом оказывается
    // самым доступным, и правило дублирует порядок обхода. Оно оставлено как
    // страховка на случай перестановки записей в каталоге. Проверяем не сам
    // код правила, а требуемое СВОЙСТВО результата — независимую формулировку.
    static const float Rlist[] = { 1.0f, 1e6f, 80e6f, 250e6f, 500e6f };
    for (float R : Rlist) {
      const char* g = afeSuggestAmp(R, 1);
      if (!g) continue;
      uint8_t gs = AMP_CATALOG[ampIndexOf(g)].supply;
      float   gd = afeCheckFit(g, R).driftPhPerC;
      if (gd < AFE_DRIFT_NEGLIGIBLE) gd = 0.0f;
      bool ok = true;
      for (uint8_t i = 0; i < AMP_CATALOG_COUNT; i++) {
        const AmpType& a = AMP_CATALOG[i];
        if (!a.unipolar5V) continue;
        // Кондуктометр исключается и здесь: он не альтернатива
        // потенциометрическому каскаду, а прибор для другой величины.
        // (Инвариант обязан повторять условия отбора, иначе он проверяет
        // не то свойство — это и всплыло после добавления EC-плат.)
        if (a.topology == TOPO_CONDUCTOMETER) continue;
        AfeFitResult r = afeCheckFit(a.key, R);
        if (r.fit != FIT_OK) continue;
        float d = (r.driftPhPerC < AFE_DRIFT_NEGLIGIBLE) ? 0.0f : r.driftPhPerC;
        // Никакой пригодный кандидат не должен быть одновременно
        // не хуже по уходу и доступнее выбранного.
        if (d <= gd + 1e-9f && a.supply < gs) ok = false;
      }
      chk("выбран не хуже любого равного по уходу", ok);
    }
  }

  printf("\n10) ОВП на LM358: имеющиеся платы применимы полноценно\n");
  {
    afeBindReset();
    afeBindRegister("orp_anode", R_ERP101);
    afeSelectAmp("orp_anode", "lm358");
    AfeFitResult r = afeCheckChannel("orp_anode");
    printf("       смещение %.6f мВ, уход %.9f pH/°C -> %s\n",
           r.offsetV * 1000, r.driftPhPerC, AFE_FIT_NAME[r.fit]);
    chk("пригоден", r.fit == FIT_OK);
    chk("подтверждается", afeConfirmSelection("orp_anode"));
    char why[160];
    chk("градуировка разрешена", afeCalibrationAllowed("orp_anode", why, sizeof(why)));
    printf("       (Ib 250 нА на 1 Ом даёт 0.25 мкВ — при разрешении ОВП\n");
    printf("        в десятые доли мВ это ничто; платы не пропадают)\n");
  }

  printf("\n11) Предельное сопротивление источника считается для каждого типа\n");
  {
    struct { const char* k; float wantMOhm; } t[] = {
      { "lm358",   4.0f },        // 1.0 В / 250 нА
      { "mcp6002", 122500.0f },   // 2.45 В / 20 пА
    };
    for (auto& x : t) {
      AfeFitResult r = afeCheckFit(x.k, 1e6f);
      printf("       %-10s предел источника %.1f МОм\n", x.k, r.maxSourceOhm / 1e6f);
      chk("совпало с расчётом", near_(r.maxSourceOhm / 1e6f, x.wantMOhm, x.wantMOhm * 0.02f));
    }
  }

  printf("\n12) Вырожденные входы не роняют модуль\n");
  {
    afeBindReset();
    chk("несуществующий канал -> FIT_NOT_SET",
        afeCheckChannel("нет_канала").fit == FIT_NOT_SET);
    chk("выбор для несуществующего канала отвергнут",
        !afeSelectAmp("нет_канала", "mcp6002"));
    afeBindRegister("x", R_ESL6307);
    chk("неизвестный тип отвергнут", !afeSelectAmp("x", "выдуманный_оу"));
    chk("пустой ключ отвергнут", !afeSelectAmp("x", ""));
    AfeFitResult r = afeCheckFit("выдуманный_оу", 1e6f);
    chk("неизвестный тип -> FIT_UNKNOWN_TYPE", r.fit == FIT_UNKNOWN_TYPE);
    r = afeCheckFit("mcp6002", NAN);
    chk("NAN сопротивления не роняет", isfinite(r.offsetV));
    chk("подтверждение несуществующего канала отвергнуто",
        !afeConfirmSelection("нет_канала"));
  }

  printf("\n13) Сводка канала читаема и содержит состояние\n");
  {
    afeBindReset();
    afeBindRegister("ph_cath_out", R_ESL6307);
    char d[160];
    afeDescribe("ph_cath_out", d, sizeof(d));
    printf("       %s\n", d);
    chk("видно, что усилитель не выбран", strstr(d, "не выбран") != nullptr);
    afeSelectAmp("ph_cath_out", "mcp6002_ad620");
    afeConfirmSelection("ph_cath_out");
    afeDescribe("ph_cath_out", d, sizeof(d));
    printf("       %s\n", d);
    chk("видно имя типа", strstr(d, "mcp6002_ad620") != nullptr);
    chk("видно подтверждение", strstr(d, "подтверждён") != nullptr);
  }


  printf("\n14) EC-платы LMV324B+CD4060BM: пригодность решает не Ib, а ЯЧЕЙКА\n");
  {
    // Для EC входной ток ОУ безразличен — ячейка низкоомная. Ограничивают
    // окно чувствительности делителя и поляризация электродов.
    // Ожидания уточнены после введения проверки тока возбуждения.
    // Раньше все концентрированные растворы получали вердикт «слишком
    // проводящий» (нарушение окна делителя). Теперь для них называется
    // более жёсткая и более ранняя причина: выход LMV324B физически не
    // отдаст нужный ток. Разница практическая: окно делителя можно было бы
    // подвинуть заменой резистора, а предел по току — нельзя.
    struct { const char* n; float sigma; uint8_t want; } t[] = {
      { "промывная вода   2 мСм/см",   2.0f,   EC_FIT_OK             },
      { "Na2SO4 0.1 M    18 мСм/см",  18.0f,   EC_FIT_OVERCURRENT    },
      { "Na2SO4 0.5 M    60 мСм/см",  60.0f,   EC_FIT_OVERCURRENT    },
      { "NaOH 0.5 M     100 мСм/см", 100.0f,   EC_FIT_OVERCURRENT    },
      { "дистиллят    0.002 мСм/см",   0.002f, EC_FIT_TOO_PURE       },
    };
    printf("       Заводская ячейка K=1, частота 1 кГц:\n");
    for (auto& x : t) {
      EcFitResult r = ecCheckCell(x.sigma, 1.0f, 1.0f, 1000.0f);
      printf("         %-28s R=%8.0f Ом -> %s\n", x.n, r.cellROhm, EC_FIT_NAME[r.fit]);
      chk("вердикт совпал", r.fit == x.want);
    }
    printf("       (католит превышает диапазон заводской платы в 50 раз —\n");
    printf("        это ограничение окна делителя, а не точности)\n");
  }

  printf("\n15) Подсказка по константе ячейки возвращает раствор в окно\n");
  {
    EcFitResult bad = ecCheckCell(100.0f, 1.0f, 1.0f, 1000.0f);
    printf("       католит с K=1: %s\n", bad.reason);
    chk("непригоден", bad.fit == EC_FIT_OVERCURRENT);
    printf("       ток %.0f мА при пределе %.0f мА\n",
           bad.excCurrentA * 1000.0f, EC_I_MAX_A * 1000.0f);
    chk("подсказка по K выдана", isfinite(bad.suggestK) && bad.suggestK > 1.0f);
    printf("       рекомендованная K = %.1f\n", bad.suggestK);

    // Применяем подсказку и проверяем, что теперь пригодно
    EcFitResult good = ecCheckCell(100.0f, bad.suggestK, 0.126f, 16000.0f);
    printf("       с K=%.1f и 16 кГц: R=%.0f Ом, %s\n",
           bad.suggestK, good.cellROhm, EC_FIT_NAME[good.fit]);
    chk("после доработки пригоден", good.fit == EC_FIT_OK);
    chk("сопротивление в окне",
        good.cellROhm >= EC_R_MIN_OHM && good.cellROhm <= EC_R_MAX_OHM);
  }

  printf("\n16) Поляризация электродов проверяется ОТДЕЛЬНО от окна\n");
  {
    // Сопротивление в окне, но частота мала — плата покажет не проводимость,
    // а импеданс двойного слоя.
    EcFitResult r = ecCheckCell(100.0f, 25.0f, 0.126f, 1000.0f);
    printf("       K=25, 1 кГц: R=%.0f Ом (в окне), поляризация %.1f %%\n",
           r.cellROhm, r.polarPercent);
    chk("сопротивление в окне", r.cellROhm >= EC_R_MIN_OHM && r.cellROhm <= EC_R_MAX_OHM);
    chk("но канал забракован по поляризации", r.fit == EC_FIT_POLARIZED);
    chk("названа требуемая частота", isfinite(r.needFreqHz) && r.needFreqHz > 1000.0f);
    printf("       требуется %.0f Гц: %s\n", r.needFreqHz, r.reason);

    EcFitResult ok = ecCheckCell(100.0f, 25.0f, 0.126f, r.needFreqHz * 1.2f);
    chk("на рекомендованной частоте пригоден", ok.fit == EC_FIT_OK);
    printf("       (CD4060: перепайка перемычки на более ранний выход Q4)\n");
  }

  printf("\n17) Порядок проверок: окно важнее частоты\n");
  {
    // Раствор вне окна И частота мала. Сообщить надо про ЯЧЕЙКУ: пока
    // сопротивление вне окна, требуемая частота не имеет смысла.
    EcFitResult r = ecCheckCell(100.0f, 1.0f, 1.0f, 100.0f);
    printf("       K=1, 100 Гц: %s\n", EC_FIT_NAME[r.fit]);
    chk("сообщается про ячейку, а не про частоту", r.fit == EC_FIT_OVERCURRENT);
    chk("в причине названа константа", strstr(r.reason, "K") != nullptr);
    printf("       (сначала ячейка, потом частота — иначе оператор поднимет\n");
    printf("        частоту и всё равно ничего не измерит)\n");
  }

  printf("\n18) Температурная компенсация УЭП: 2 %%/°C против 0.3 %% у pH\n");
  {
    const float alpha = 0.02f;
    struct { float t; float raw; float want; } t[] = {
      { 25.0f, 100.0f, 100.0f },
      { 30.0f, 110.0f, 100.0f },
      { 20.0f,  90.0f, 100.0f },
    };
    for (auto& x : t) {
      float c = ecCompensate(x.raw, x.t, alpha);
      printf("       %.0f °C, измерено %.1f -> приведено %.2f мСм/см\n", x.t, x.raw, c);
      chk("приведение верно", near_(c, x.want, 0.5f));
    }
    // Цена ошибки термометра
    float e05 = ecCompensate(100.0f, 25.5f, alpha);
    printf("       ошибка термометра 0.5 °C -> %.2f вместо 100.00 (%.1f %%)\n",
           e05, fabsf(e05 - 100.0f));
    chk("0.5 °C даёт около 1 %%", near_(fabsf(e05 - 100.0f), 1.0f, 0.1f));
    chk("NAN не роняет", !isfinite(ecCompensate(NAN, 25.0f, alpha)));
    // Отрицательная абсурдная температура ловится и запасной проверкой
    // множителя (k = -9.5 < 0.1), поэтому она НЕ проверяет диапазон.
    chk("абсурдный холод отвергнут", !isfinite(ecCompensate(100.0f, -500.0f, alpha)));
    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ: снятие явного диапазона температур тест не
    // ронял. Нужен случай с БОЛЬШИМ ПОЛОЖИТЕЛЬНЫМ множителем — там проверка
    // k < 0.1 бессильна: при T = 500 °C k = 10.5, функция вернула бы
    // «правдоподобные» 9.52 мСм/см вместо отказа.
    printf("       T=500 °C: множитель k = %.1f, без проверки диапазона вышло бы %.2f\n",
           1.0f + alpha * (500.0f - 25.0f), 100.0f / (1.0f + alpha * (500.0f - 25.0f)));
    chk("абсурдный перегрев отвергнут", !isfinite(ecCompensate(100.0f, 500.0f, alpha)));
    chk("граница 130 °C: чуть выше — отказ", !isfinite(ecCompensate(100.0f, 131.0f, alpha)));
    chk("рабочий диапазон проходит", isfinite(ecCompensate(100.0f, 60.0f, alpha)));
    printf("       (термометр обязателен В ТОЙ ЖЕ точке: без него EC бессмыслен)\n");
  }

  printf("\n19) Вырожденные входы EC не роняют модуль\n");
  {
    chk("нулевая проводимость", ecCheckCell(0.0f, 1.0f, 1.0f, 1000.0f).fit != EC_FIT_OK);
    chk("отрицательная K", ecCheckCell(10.0f, -1.0f, 1.0f, 1000.0f).fit != EC_FIT_OK);
    chk("NAN проводимости", ecCheckCell(NAN, 1.0f, 1.0f, 1000.0f).fit != EC_FIT_OK);
    // Площадь и частота необязательны: без них проверяется только окно
    EcFitResult r = ecCheckCell(2.0f, 1.0f, NAN, NAN);
    chk("без данных о поляризации окно всё равно проверено", r.fit == EC_FIT_OK);
    chk("поляризация не вычислена", !isfinite(r.polarPercent));
  }


  printf("\n20) Материал электрода EC: графит облегчает задачу, а не усложняет\n");
  {
    // Ячейка: K=25, площадь 0.126 см², католит 100 мСм/см -> R = 250 Ом
    struct { uint8_t mat; const char* n; } m[] = {
      { EC_MAT_STEEL,       "нержавейка"      },
      { EC_MAT_GRAPHITE,    "графит плотный"  },
      { EC_MAT_GRAPHITE_POR,"графит пористый" },
    };
    float needSteel = 0, needGraph = 0;
    for (auto& x : m) {
      EcFitResult r = ecCheckCell(100.0f, 25.0f, 0.126f, 1000.0f, x.mat);
      printf("       %-16s поляризация %6.1f %%, нужна f = %6.0f Гц\n",
             x.n, r.polarPercent, r.needFreqHz);
      if (x.mat == EC_MAT_STEEL)    needSteel = r.needFreqHz;
      if (x.mat == EC_MAT_GRAPHITE) needGraph = r.needFreqHz;
    }
    chk("графиту нужна МЕНЬШАЯ частота", needGraph < needSteel);
    printf("       отношение %.1f раза\n", needSteel / needGraph);
    chk("выигрыш около трёх раз", near_(needSteel / needGraph, 3.33f, 0.2f));
    printf("       (у графита активная площадь больше геометрической, ёмкость\n");
    printf("        двойного слоя выше, импеданс поляризации НИЖЕ)\n");

    // Графит на 4 кГц уже проходит, нержавейка — ещё нет
    chk("графит на 4 кГц пригоден",
        ecCheckCell(100.0f, 25.0f, 0.126f, 4000.0f, EC_MAT_GRAPHITE).fit == EC_FIT_OK);
    chk("нержавейка на 4 кГц ещё нет",
        ecCheckCell(100.0f, 25.0f, 0.126f, 4000.0f, EC_MAT_STEEL).fit == EC_FIT_POLARIZED);
  }

  printf("\n21) Стойкость материала в анолите\n");
  {
    chk("графит стоек в кислоте", ecMatAcidStable(EC_MAT_GRAPHITE));
    chk("платина стойка", ecMatAcidStable(EC_MAT_PLATINUM));
    chk("нержавейка НЕ рекомендуется", !ecMatAcidStable(EC_MAT_STEEL));
    printf("       (в анолите pH 1-2 нержавейка пассивируется; рост окисной\n");
    printf("        плёнки меняет константу ячейки во времени — медленный дрейф,\n");
    printf("        который трудно заметить без периодической поверки по KCl)\n");
  }


  printf("\n22) Ячейка 316L: проверка предложенной геометрии\n");
  {
    // Пользователь предложил пластины 40x10 мм в трубе ППР 14.4 мм.
    // Для параллельных пластин ток идёт ПОПЕРЁК зазора: K = d/(L*W).
    // Длина вдоль потока не удлиняет путь тока, а увеличивает площадь,
    // то есть УМЕНЬШАЕТ константу.
    const float sigmaCath = 100.0f;      // мСм/см, католит
    struct { const char* n; float d_cm, L_cm, W_cm; } g[] = {
      { "исходная 40x10 мм, зазор 12 мм", 1.2f, 4.0f, 1.0f },
      { "укороченная 5x10 мм, зазор 12 мм", 1.2f, 0.5f, 1.0f },
      { "малая 3x3 мм, зазор 12 мм",      1.2f, 0.3f, 0.3f },
    };
    for (auto& x : g) {
      float K = x.d_cm / (x.L_cm * x.W_cm);
      float area = x.L_cm * x.W_cm;
      EcFitResult r = ecCheckCell(sigmaCath, K, area, 16000.0f, EC_MAT_STEEL);
      printf("       %-34s K=%6.2f R=%6.0f Ом I=%5.1f мА -> %s\n",
             x.n, K, r.cellROhm, r.excCurrentA * 1000.0f, EC_FIT_NAME[r.fit]);
    }
    float Kbig = 1.2f / (4.0f * 1.0f);
    chk("исходная геометрия непригодна",
        ecCheckCell(sigmaCath, Kbig, 4.0f, 16000.0f, EC_MAT_STEEL).fit != EC_FIT_OK);
    float Ksmall = 1.2f / (0.3f * 0.3f);
    // ИСПРАВЛЕНО ПОСЛЕ ПРОГОНА: я ожидал, что 3x3 мм на 16 кГц пройдут,
    // но тест показал EC_FIT_POLARIZED. Требуемая частота для 316L при
    // R = 133 Ом составляет 22 кГц — выше, чем даёт Q4 при генераторе
    // 256 кГц. Нужен генератор 512 кГц (тогда Q4 = 32 кГц) либо графит,
    // которому при той же геометрии хватает 6.6 кГц.
    EcFitResult at16 = ecCheckCell(sigmaCath, Ksmall, 0.09f, 16000.0f, EC_MAT_STEEL);
    printf("       пластины 3x3 мм, K = %.1f: на 16 кГц -> %s (нужно %.0f Гц)\n",
           Ksmall, EC_FIT_NAME[at16.fit], at16.needFreqHz);
    chk("на 16 кГц ещё поляризация", at16.fit == EC_FIT_POLARIZED);
    EcFitResult ok = ecCheckCell(sigmaCath, Ksmall, 0.09f, 32000.0f, EC_MAT_STEEL);
    chk("на 32 кГц (генератор 512 кГц) пригодна", ok.fit == EC_FIT_OK);
    EcFitResult gr = ecCheckCell(sigmaCath, Ksmall, 0.09f, 16000.0f, EC_MAT_GRAPHITE);
    chk("графит той же геометрии проходит уже на 16 кГц", gr.fit == EC_FIT_OK);
    printf("       (пластины надо УКОРОТИТЬ с 40 мм до ~3 мм вдоль потока,\n");
    printf("        либо снизить напряжение возбуждения, либо сузить канал)\n");
  }

  printf("\n23) Снижение напряжения возбуждения расширяет выбор геометрии\n");
  {
    // Ток пропорционален напряжению. При 0.5 В вместо 3.3 В допустима
    // ячейка вшестеро низкоомнее, то есть пластины вшестеро крупнее.
    const float K = 1.2f / (1.0f * 1.0f);     // пластины 10x10 мм, зазор 12 мм
    EcFitResult hi = ecCheckCell(100.0f, K, 1.0f, 16000.0f, EC_MAT_STEEL, 3.3f);
    // ИСПРАВЛЕНО: 0.5 В дают 20.8 мА — на 4 % выше предела. Нужно 0.4 В.
    EcFitResult lo = ecCheckCell(100.0f, K, 1.0f, 32000.0f, EC_MAT_STEEL, 0.4f);
    printf("       пластины 10x10 мм, K = %.1f, R = %.0f Ом\n", K, hi.cellROhm);
    printf("         возбуждение 3.3 В: ток %5.1f мА -> %s\n",
           hi.excCurrentA * 1000.0f, EC_FIT_NAME[hi.fit]);
    printf("         возбуждение 0.4 В: ток %5.1f мА -> %s\n",
           lo.excCurrentA * 1000.0f, EC_FIT_NAME[lo.fit]);
    chk("при 3.3 В ток превышен", hi.fit == EC_FIT_OVERCURRENT);
    chk("при 0.4 В ток допустим", lo.excCurrentA <= EC_I_MAX_A);
    printf("       (цена: отклик падает в 8 раз, растёт влияние шума;\n");
    printf("        и всё равно нужны 32 кГц из-за большой площади пластин)\n");
  }

  printf("\n24) Ток проверяется РАНЬШЕ окна делителя\n");
  {
    // R = 24 Ом: и ток превышен, и окно нарушено. Сообщить надо про ток —
    // окно можно подвинуть заменой резистора, предел по току нельзя.
    EcFitResult r = ecCheckCell(100.0f, 2.4f, 0.5f, 16000.0f, EC_MAT_STEEL);
    printf("       R = %.0f Ом: %s\n", r.cellROhm, r.reason);
    chk("названа причина по току", r.fit == EC_FIT_OVERCURRENT);
    chk("в тексте есть требуемая K", strstr(r.reason, "K >=") != nullptr);
  }


  printf("\n25) Плата опознана: TDS Meter V1.0 = DFRobot SEN0244\n");
  {
    // Расчёт по ОФИЦИАЛЬНОЙ схеме, а не по типовой. Ключевое отличие:
    // R6 = 10 кОм последовательно с зондом ограничивает ток 0.3 мА,
    // поэтому прежняя проверка "выход ОУ не прокачает" здесь неприменима.
    // ИСПРАВЛЕНО: времязадающий резистор — R2 = 6.8 кОм, а не R1 = 100 кОм.
    // R1 стоит у вывода 12 (RST) и подтягивает сброс. Проверка версии:
    // CD4060 требует Rs >= 2*Rtc; при Rtc = 100к и Rs = 6.8к правило нарушено
    // в 30 раз, схема не работала бы. Верна обратная расстановка.
    float f = ecSen0244FreqStock();
    printf("       генератор Rtc=6.8к C4=1нФ, выход Q4 -> %.0f Гц\n", f);
    chk("частота штатной платы ~4 кГц", near_(f, 3996.0f, 50.0f));
    float wrong = ecSen0244Freq(100e3f, 1e-9f, 4);
    printf("       (прежняя ошибочная версия давала бы %.0f Гц)\n", wrong);
    chk("версии различаются в 15 раз", near_(f / wrong, 14.7f, 0.5f));

    // Ток при любой ячейке мал
    EcFitResult r = ecCheckSen0244(100.0f, 50.0f, 0.94f, f, EC_MAT_GRAPHITE);
    printf("       ячейка K=50 в католите: R=%.0f Ом, ток %.3f мА\n",
           r.cellROhm, r.excCurrentA * 1000.0f);
    chk("ток ограничен резистором платы", r.excCurrentA < 0.001f);
    printf("       (прежняя модель требовала бы ток < 20 мА и была права\n");
    printf("        для типовой схемы, но не для этой платы)\n");
  }

  printf("\n26) Ограничивает ВЕРХ ШКАЛЫ: 1000 ppm = 2 мСм/см при K=1\n");
  {
    struct { const char* n; float sigma; float K; uint8_t want; } t[] = {
      { "католит, штатный зонд K=1",   100.0f,  1.0f, EC_FIT_TOO_CONDUCTIVE },
      { "католит, ячейка K=10",        100.0f, 10.0f, EC_FIT_TOO_CONDUCTIVE },
      { "католит, ячейка K=50",        100.0f, 50.0f, EC_FIT_OK             },
      { "анолит, ячейка K=50",          42.0f, 50.0f, EC_FIT_OK             },
      { "промывная вода, ячейка K=50",   2.0f, 50.0f, EC_FIT_OK             },
    };
    for (auto& x : t) {
      EcFitResult r = ecCheckSen0244(x.sigma, x.K, 0.94f, ecSen0244FreqStock(), EC_MAT_GRAPHITE);
      printf("       %-30s R=%7.0f Ом -> %s\n", x.n, r.cellROhm, EC_FIT_NAME[r.fit]);
      chk("вердикт совпал", r.fit == x.want);
    }
    EcFitResult bad = ecCheckSen0244(100.0f, 1.0f, 0.94f, ecSen0244FreqStock(), EC_MAT_GRAPHITE);
    printf("       %s\n", bad.reason);
    chk("названа требуемая константа", isfinite(bad.suggestK) && bad.suggestK >= 50.0f);
  }

  printf("\n27) ПЕРЕСМОТРЕНО: при 4 кГц правка платы не нужна ни для одного варианта\n");
  {
    const float K = 50.0f;
    const float f = ecSen0244FreqStock();
    const float A_wide   = 3.14159f * 0.3f * 1.0f;   // кольца 10 мм, втулка 3 мм
    const float A_narrow = 3.14159f * 0.3f * 0.3f;   // кольца 3 мм
    struct { const char* n; float A; uint8_t mat; } t[] = {
      { "графит, кольца 10 мм", A_wide,   EC_MAT_GRAPHITE },
      { "графит, кольца 3 мм",  A_narrow, EC_MAT_GRAPHITE },
      { "316L,   кольца 10 мм", A_wide,   EC_MAT_STEEL    },
      { "316L,   кольца 3 мм",  A_narrow, EC_MAT_STEEL    },
    };
    for (auto& x : t) {
      EcFitResult r = ecCheckSen0244(100.0f, K, x.A, f, x.mat);
      printf("       %-22s нужно %6.0f Гц, есть %.0f Гц -> %s\n",
             x.n, r.needFreqHz, f, EC_FIT_NAME[r.fit]);
      chk("проходит на штатной частоте", r.fit == EC_FIT_OK);
    }
    printf("       (рекомендация заменить C4 на 100 пФ ОТМЕНЯЕТСЯ:\n");
    printf("        она следовала из заниженной вдвое-впятнадцатеро частоты)\n");

    // Пластины 3x3 мм остаются непроходными: у них мала площадь,
    // а значит велика требуемая частота.
    EcFitResult pl = ecCheckSen0244(100.0f, K, 0.09f, f, EC_MAT_STEEL);
    printf("       316L пластины 3x3 мм: нужно %.0f Гц -> %s\n",
           pl.needFreqHz, EC_FIT_NAME[pl.fit]);
    chk("мелкие пластины не проходят", pl.fit == EC_FIT_POLARIZED);
    printf("       (ещё довод в пользу колец: у них площадь больше при той же K)\n");
  }

  printf("\n28) У CD4060 нет выходов ниже Q4 — потолок частоты аппаратный\n");
  {
    chk("Q4 доступен", isfinite(ecSen0244Freq(6.8e3f, 1e-9f, 4)));
    chk("Q3 не существует", !isfinite(ecSen0244Freq(6.8e3f, 1e-9f, 3)));
    chk("Q1 не существует", !isfinite(ecSen0244Freq(6.8e3f, 1e-9f, 1)));
    chk("Q14 доступен", isfinite(ecSen0244Freq(6.8e3f, 1e-9f, 14)));
    chk("Q15 не существует", !isfinite(ecSen0244Freq(6.8e3f, 1e-9f, 15)));
    printf("       (выведены Q4..Q10 и Q12..Q14; поднять частоту перемычкой\n");
    printf("        выше fosc/16 нельзя — только заменой C4 или Rtc)\n");

    // Если на вашей плате разведён другой выход — что тогда
    printf("       На случай, если разведён не Q4:\n");
    for (uint8_t q = 4; q <= 7; q++) {
      float fq = ecSen0244Freq(6.8e3f, 1e-9f, q);
      EcFitResult r = ecCheckSen0244(100.0f, 50.0f, 3.14159f*0.3f*0.3f, fq, EC_MAT_STEEL);
      printf("         Q%u: %6.0f Гц -> узкие кольца 316L %s\n",
             q, fq, r.fit == EC_FIT_OK ? "проходят" : "НЕ проходят");
    }
    chk("Q6 уже недостаточен для узких колец 316L",
        ecCheckSen0244(100.0f, 50.0f, 3.14159f*0.3f*0.3f,
                       ecSen0244Freq(6.8e3f,1e-9f,6), EC_MAT_STEEL).fit != EC_FIT_OK);
  }

  printf("\n=== ИТОГО: %s (провалов %d) ===\n",
         fails ? "ЕСТЬ ПРОВАЛЫ" : "ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ", fails);
  return fails ? 1 : 0;
}
