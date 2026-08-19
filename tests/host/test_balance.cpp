// [build6.00] Материальный баланс с отбором проб на титрование.
// Главное, что проверяется: выход по току ВОССТАНАВЛИВАЕТСЯ ТОЧНО, если
// вести журнал отборов, и занижается на 2..9 % без него.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails = 0;
static void chk(const char* n, bool ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", n); if (!ok) fails++; }
static bool near_(float a, float b, float e) { return fabsf(a - b) < e; }

#include "../../firmware/main/sample_balance.h"

// Модель опыта: ток I, время T, истинный выход ETA. Возвращает конечную
// концентрацию, попутно регистрируя отборы. Та же схема, что в
// tools/sampling_balance.py — числа должны совпасть.
static float simulateRun(float v0L, float I, uint32_t T, float eta,
                         float aliquotL, int nSamples, bool logThem) {
  sbReset(v0L);
  sb.chargeC = I * (float)T;
  sb.runSec = T;
  double V = v0L, n = 0.0;
  int ti = 0;
  for (uint32_t t = 0; t < T; t++) {
    n += (double)eta * I / SB_FARADAY;
    if (nSamples > 0 && ti < nSamples) {
      uint32_t tS = (uint32_t)((double)T * (ti + 1) / (nSamples + 1));
      if (t >= tS) {
        double c = n / V;
        n -= c * aliquotL;
        V -= aliquotL;
        if (logThem) sbAddSample(t, aliquotL, (float)c, (float)(c * 200.0));
        ti++;
      }
    }
  }
  return (float)(n / V);
}

int main() {
  printf("=== BUILD6 БАЛАНС С ОТБОРОМ ПРОБ ===\n\n");

  printf("1) ГЛАВНОЕ: без учёта отборов выход по току ЗАНИЖАЕТСЯ\n");
  {
    const float ETA = 0.90f, I = 1.0f;
    const uint32_t T = 4 * 3600;
    struct { float al; int n; float wantNaive; } t[] = {
      { 0.005f, 2, 89.10f },
      { 0.005f, 5, 87.72f },
      { 0.005f, 9, 85.84f },
      { 0.010f, 9, 81.42f },
    };
    for (auto& x : t) {
      float cf = simulateRun(0.500f, I, T, ETA, x.al, x.n, true);
      SbResult r = sbEvaluate(cf, 1.0f);
      printf("       %.0f мл x %d: с учётом %.2f %%, без учёта %.2f %%\n",
             x.al * 1000, x.n, r.efficiency * 100, r.efficiencyNaive * 100);
      chk("с учётом восстановлено точно", near_(r.efficiency * 100, ETA * 100, 0.05f));
      chk("без учёта совпало с моделью Python",
          near_(r.efficiencyNaive * 100, x.wantNaive, 0.15f));
    }
    printf("       (числа сверены с tools/sampling_balance.py — независимая\n");
    printf("        реализация той же модели на Python)\n");
  }

  printf("\n2) Объём НЕ константа: каждая проба его уменьшает\n");
  {
    sbReset(0.500f);
    chk("начальный объём", near_(sbVolumeNow(), 0.500f, 1e-6f));
    sbAddSample(1000, 0.005f, 0.10f, 20.0f);
    sbAddSample(2000, 0.005f, 0.20f, 40.0f);
    chk("после двух проб по 5 мл", near_(sbVolumeNow(), 0.490f, 1e-6f));
    chk("объём в момент до второй пробы", near_(sbVolumeAt(1500), 0.495f, 1e-6f));
    chk("доля изъятого", near_(sbRemovedFrac(), 0.02f, 1e-4f));
    printf("       изъято вещества %.5f моль\n", sbRemovedMol());
    chk("вещество посчитано", near_(sbRemovedMol(), 0.005f*0.10f + 0.005f*0.20f, 1e-6f));
  }

  printf("\n3) Отбор больше остатка отвергается\n");
  {
    sbReset(0.020f);
    chk("нормальная проба принята", sbAddSample(100, 0.005f, 0.1f, 20.0f));
    chk("проба больше остатка отвергнута", !sbAddSample(200, 0.020f, 0.1f, 20.0f));
    chk("отрицательный объём отвергнут", !sbAddSample(300, -0.005f, 0.1f, 20.0f));
    chk("абсурдная концентрация отвергнута", !sbAddSample(400, 0.001f, 50.0f, 20.0f));
    chk("NAN отвергнут", !sbAddSample(500, NAN, 0.1f, 20.0f));
  }

  printf("\n4) Привязка кривой УЭП к точкам титрования\n");
  {
    // Коэффициент пересчёта плывёт: состав смеси меняется по ходу опыта.
    // Между точками он интерполируется — неселективность перестаёт мешать.
    sbReset(0.500f);
    sbAddSample(0,     0.005f, 0.100f, 20.0f);   // k = 0.00500
    sbAddSample(7200,  0.005f, 0.200f, 36.0f);   // k = 0.00556
    sbAddSample(14400, 0.005f, 0.300f, 50.0f);   // k = 0.00600

    float c0 = sbConcFromEC(20.0f, 0);
    float c2 = sbConcFromEC(36.0f, 7200);
    printf("       в точках привязки: %.4f и %.4f М\n", c0, c2);
    chk("в точке привязки совпадает с титрованием", near_(c0, 0.100f, 1e-4f));
    chk("во второй точке тоже", near_(c2, 0.200f, 1e-4f));

    // Между точками коэффициент интерполируется
    float cMid = sbConcFromEC(28.0f, 3600);
    float kMid = 0.00500f + (0.00556f - 0.00500f) * 0.5f;
    printf("       между точками (УЭП 28 на 1 ч): %.4f М\n", cMid);
    chk("интерполяция коэффициента", near_(cMid, kMid * 28.0f, 1e-3f));

    // За пределами диапазона берётся крайний коэффициент
    float cLate = sbConcFromEC(60.0f, 20000);
    chk("экстраполяция использует крайнюю точку", isfinite(cLate));
    printf("       (справочный коэффициент непригоден: состав смеси меняется,\n");
    printf("        УЭП не отличает NaOH от Na2SO4)\n");
  }

  printf("\n5) Контроль выпадения точки — то, чего не даст пара точек\n");
  {
    sbReset(0.500f);
    sbAddSample(0,     0.005f, 0.100f, 20.0f);
    sbAddSample(3600,  0.005f, 0.150f, 30.0f);   // норма
    sbAddSample(7200,  0.005f, 0.200f, 40.0f);
    float good = sbOutlierScore(1);
    printf("       нормальная точка: отклонение %.4f\n", good);
    chk("нормальная точка не выпадает", isfinite(good) && good < 0.05f);

    // Портим среднюю точку: недолив пипетки дал заниженный результат
    sb.rec[1].concMolL = 0.120f;
    float bad = sbOutlierScore(1);
    printf("       после ошибки отбора: отклонение %.4f\n", bad);
    chk("ошибка отбора обнаружена", isfinite(bad) && bad > 0.15f);

    chk("краевую точку так не проверить", !isfinite(sbOutlierScore(0)));
    printf("       (при двух точках контроль принципиально невозможен —\n");
    printf("        не с чем сравнивать)\n");
  }

  printf("\n6) Блокировка при чрезмерном изъятии\n");
  {
    const float ETA = 0.90f;
    // 9 проб по 10 мл = 18 % объёма
    float cf = simulateRun(0.500f, 1.0f, 4*3600, ETA, 0.010f, 9, true);
    SbResult r = sbEvaluate(cf, 1.0f);
    printf("       изъято %.0f %%: %s\n", r.removedFrac * 100, SB_VERDICT_NAME[r.verdict]);
    chk("результат отклонён", r.verdict == SB_DENY_SAMPLING);
    chk("в причине названа плотность тока", strstr(r.reason, "плотность") != nullptr);

    // 5 проб по 5 мл = 5 % — норма
    cf = simulateRun(0.500f, 1.0f, 4*3600, ETA, 0.005f, 5, true);
    r = sbEvaluate(cf, 1.0f);
    printf("       изъято %.0f %%: %s\n", r.removedFrac * 100, SB_VERDICT_NAME[r.verdict]);
    chk("нормальный план принят", r.verdict == SB_OK);
    printf("       поправка изменила выход на %.1f %%\n", r.correctionPct);
    chk("поправка существенна", r.correctionPct > 2.0f);
    printf("       (при 15 %% изъятия меняется плотность тока на единицу\n");
    printf("        объёма — это уже другие условия, а не погрешность)\n");
  }

  printf("\n7) Вырожденные входы\n");
  {
    sbReset(0.500f);
    sb.chargeC = 0.0f;
    chk("нулевой заряд -> NAN", !isfinite(sbCurrentEfficiency(0.3f, 1.0f)));
    sb.chargeC = 14400.0f;
    chk("отрицательная концентрация -> NAN", !isfinite(sbCurrentEfficiency(-1.0f, 1.0f)));
    chk("нулевое z -> NAN", !isfinite(sbCurrentEfficiency(0.3f, 0.0f)));
    SbResult r = sbEvaluate(NAN, 1.0f);
    chk("NAN концентрации -> отказ", r.verdict == SB_DENY_NODATA);
    sbReset(NAN);
    chk("некорректный начальный объём -> NAN", !isfinite(sbVolumeNow()));
  }

  printf("\n=== ИТОГО: %s (провалов %d) ===\n",
         fails ? "ЕСТЬ ПРОВАЛЫ" : "ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ", fails);
  return fails ? 1 : 0;
}
