// [build6.00] Аттестация аналогового каскада: Iвх, коэффициент передачи,
// насыщение, утечка монтажа.
// Ключевой сценарий проверки — LM358 на плате: резистор 1 ГОм при токе 20 нА
// уходит в насыщение, и модуль обязан сообщить об этом, а НЕ выдать
// заниженное число как измеренный ток.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails = 0;
static void chk(const char* n, bool ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", n); if (!ok) fails++; }
static bool near_(float a, float b, float e) { return fabsf(a - b) < e; }

#include "../../firmware/node/afe_probe.h"

// Простейший ГПСЧ: тесты должны быть воспроизводимыми, поэтому не rand().
static uint32_t rng = 12345;
static float noise(float sd) {
  rng = rng * 1664525u + 1013904223u;
  float u1 = ((rng >> 8) & 0xFFFF) / 65535.0f + 1e-7f;
  rng = rng * 1664525u + 1013904223u;
  float u2 = ((rng >> 8) & 0xFFFF) / 65535.0f;
  return sd * sqrtf(-2.0f * logf(u1)) * cosf(6.2831853f * u2);
}

/** Модель платы: выход = смещение + Ib*R*K, с ограничением рельсами. */
static AfeSeries simulate(float vmid, float ib, float R, float K,
                          float sd, uint16_t n, float drift = 0.0f) {
  AfeSeries s; afeSeriesInit(s); float m2 = 0;
  for (uint16_t i = 0; i < n; i++) {
    float v = vmid + ib * R * K + noise(sd) + drift * (float)i / (float)n;
    if (v > AFE_RAIL_HIGH) v = AFE_RAIL_HIGH;      // упор в рельсу
    if (v < AFE_RAIL_LOW)  v = AFE_RAIL_LOW;
    afeSeriesAdd(s, v, m2);
  }
  afeSeriesFinish(s, m2);
  return s;
}

int main() {
  printf("=== BUILD6 АТТЕСТАЦИЯ АНАЛОГОВОГО КАСКАДА ===\n\n");

  printf("1) Накопление серии: среднее и СКО считаются устойчиво\n");
  {
    AfeSeries s = simulate(2.5f, 0, 1e9f, 1.0f, 30e-6f, 64);
    printf("       среднее %.6f В, СКО %.1f мкВ, n=%u\n", s.mean, s.sd * 1e6f, s.n);
    chk("среднее близко к 2.5 В", near_(s.mean, 2.5f, 2e-5f));
    chk("СКО восстановлено (~30 мкВ)", near_(s.sd, 30e-6f, 8e-6f));
    chk("насыщения нет", !s.saturated);
    printf("       (схема Уэлфорда: наивная sum(x^2)-n*mean^2 при 2.5 В и\n");
    printf("        шуме 30 мкВ на float теряет значащие цифры)\n");
  }

  printf("\n2) ГЛАВНОЕ: LM358 + резистор 1 ГОм = насыщение, а не измерение\n");
  {
    const float Ib_LM358 = 20e-9f;      // типовой ток LM358
    AfeSeries z = simulate(2.5f, 0,        1e9f, 1.0f, 30e-6f, 64);
    AfeSeries r = simulate(2.5f, Ib_LM358, 1e9f, 1.0f, 30e-6f, 64);
    printf("       ноль %.4f В, с резистором %.4f В (расчётно было бы %.1f В)\n",
           z.mean, r.mean, 2.5f + Ib_LM358 * 1e9f);
    chk("серия с резистором помечена как насыщенная", r.saturated != 0);

    AfeReport rep; memset(&rep, 0, sizeof(rep));
    snprintf(rep.channel, sizeof(rep.channel), "ph_anode_in");
    rep.rOhm = 1e9f; rep.gainK = 1.0f;
    rep.vZero = z.mean; rep.vResistor = r.mean;
    rep.saturated = r.saturated;
    rep.ibAmp = afeComputeIb(rep.vZero, rep.vResistor, rep.rOhm, rep.gainK);
    printf("       формальный расчёт дал бы Ib = %.2f нА (это НЕПРАВДА)\n", rep.ibAmp * 1e9f);
    afeJudge(rep);
    printf("       вердикт: %s | %s\n", AFE_VERDICT_NAME[rep.verdict], rep.reason);
    chk("вердикт — насыщение", rep.verdict == AFE_V_SATURATED);
    chk("ток НЕ сообщается как измеренный", !isfinite(rep.ibAmp));
    chk("в причине указана нижняя граница", strstr(rep.reason, "нА") != nullptr);
    printf("       (иначе в паспорт ушло бы 1.5 нА вместо истинных 20 нА:\n");
    printf("        занижение в 13 раз, и каскад выглядел бы почти годным)\n");
  }

  printf("\n3) Тот же LM358, но резистор 10 МОм — измерение проходит\n");
  {
    const float Ib = 20e-9f, R = 10e6f;
    AfeSeries z = simulate(2.5f, 0,  R, 1.0f, 30e-6f, 64);
    AfeSeries r = simulate(2.5f, Ib, R, 1.0f, 30e-6f, 64);
    printf("       ноль %.4f В, с резистором %.4f В (падение %.1f мВ)\n",
           z.mean, r.mean, (r.mean - z.mean) * 1000);
    chk("насыщения нет", !r.saturated);

    AfeReport rep; memset(&rep, 0, sizeof(rep));
    rep.rOhm = R; rep.gainK = 1.0f; rep.saturated = r.saturated;
    rep.vZero = z.mean; rep.vResistor = r.mean;
    rep.ibAmp = afeComputeIb(rep.vZero, rep.vResistor, rep.rOhm, rep.gainK);
    afeJudge(rep);
    printf("       Ib = %.2f нА, вердикт: %s\n", rep.ibAmp * 1e9f, AFE_VERDICT_NAME[rep.verdict]);
    chk("ток восстановлен верно", near_(rep.ibAmp, Ib, 1e-9f));
    chk("вердикт — биполярный вход", rep.verdict == AFE_V_BIPOLAR);
    printf("       (10 МОм подобран расчётом ib_method.py: при 250 нА даёт 2.5 В,\n");
    printf("        то есть перекрывает весь разброс LM358 без насыщения)\n");
  }

  printf("\n4) Полевой ОУ на 1 ГОм: измерение и вердикт «годен»\n");
  {
    struct { const char* n; float ib; uint8_t want; } cases[] = {
      { "LMC662  2 пА",  2e-12f,  AFE_V_GOOD     },
      { "CA3140 10 пА", 10e-12f,  AFE_V_GOOD     },   // ровно порог: «не более» включительно
      { "TL081  65 пА", 65e-12f,  AFE_V_MARGINAL },
      // 2 нА на 1 ГОм дают 2 В — это уже граница линейной зоны, то есть
      // насыщение. Первая редакция теста ждала здесь AFE_V_BIPOLAR, что было
      // ошибкой ожидания: определить «биполярный» этим резистором нельзя,
      // порог насыщения 2.3 нА (tools/ib_method.py). Модуль прав.
      { "утечка  2 нА",  2e-9f,   AFE_V_SATURATED },
    };
    for (auto& c : cases) {
      AfeSeries z = simulate(2.5f, 0,    1e9f, 1.0f, 30e-6f, 64);
      AfeSeries r = simulate(2.5f, c.ib, 1e9f, 1.0f, 30e-6f, 64);
      AfeReport rep; memset(&rep, 0, sizeof(rep));
      rep.rOhm = 1e9f; rep.gainK = 1.0f; rep.saturated = r.saturated;
      rep.vZero = z.mean; rep.vResistor = r.mean;
      rep.ibAmp = afeComputeIb(rep.vZero, rep.vResistor, rep.rOhm, rep.gainK);
      afeJudge(rep);
      if (isfinite(rep.ibAmp))
        printf("       %-14s -> %.2f пА, %s\n", c.n, rep.ibAmp * 1e12f, AFE_VERDICT_NAME[rep.verdict]);
      else
        printf("       %-14s -> ток не определён, %s\n", c.n, AFE_VERDICT_NAME[rep.verdict]);
      chk("вердикт совпал с ожиданием", rep.verdict == c.want);
    }
  }

  printf("\n5) Коэффициент передачи: без него ток завышается в K раз\n");
  {
    const float K = 1.5f, Ib = 5e-12f, R = 1e9f;
    AfeSeries z = simulate(2.5f, 0,  R, K, 30e-6f, 64);
    AfeSeries r = simulate(2.5f, Ib, R, K, 30e-6f, 64);

    float ibWrong = afeComputeIb(z.mean, r.mean, R, 1.0f);   // K не учтён
    float ibRight = afeComputeIb(z.mean, r.mean, R, K);
    printf("       без учёта K: %.2f пА | с учётом K=%.1f: %.2f пА | истина %.1f пА\n",
           ibWrong * 1e12f, K, ibRight * 1e12f, Ib * 1e12f);
    chk("без K ток завышен в 1.5 раза", near_(ibWrong, Ib * K, 0.3e-12f));
    chk("с K ток верен", near_(ibRight, Ib, 0.3e-12f));
    chk("ошибка перевела бы канал через порог годности",
        ibWrong > AFE_IB_LIMIT_PH * 0.5f && ibRight < AFE_IB_LIMIT_PH);

    float k = 0, resid = 0;
    chk("K определён по двум точкам",
        afeComputeGain(2.000f, 2.5f + (2.000f - 2.5f) * K,
                       3.000f, 2.5f + (3.000f - 2.5f) * K, &k, &resid));
    printf("       восстановленный K = %.4f\n", k);
    chk("значение верно", near_(k, K, 0.001f));
    chk("слишком близкие точки отвергнуты",
        !afeComputeGain(2.500f, 2.500f, 2.510f, 2.515f, &k, &resid));
    chk("абсурдный наклон отвергнут",
        !afeComputeGain(2.0f, 0.0f, 3.0f, 100.0f, &k, &resid));
  }

  printf("\n6) Утечка монтажа ловится сравнением двух резисторов\n");
  {
    const float Ib = 5e-12f, Rb = 1e9f, Rs = 100e6f;
    // Без утечки токи совпадают
    float leak0 = afeEstimateLeak(Ib, Rb, Ib, Rs);
    printf("       утечки нет: оценка Rleak = %s\n", isinf(leak0) ? "бесконечность" : "конечна");
    chk("отсутствие утечки распознано", isinf(leak0));

    // С утечкой 10 ГОм: измеренный ток занижается пропорционально Rl/(R+Rl)
    const float Rl = 10e9f;
    float ibB = Ib * Rl / (Rb + Rl);
    float ibS = Ib * Rl / (Rs + Rl);
    float est = afeEstimateLeak(ibB, Rb, ibS, Rs);
    printf("       утечка 10 ГОм: измерено %.3f и %.3f пА -> оценка %.1f ГОм\n",
           ibB * 1e12f, ibS * 1e12f, est / 1e9f);
    chk("утечка обнаружена", isfinite(est) && !isinf(est));
    chk("оценка близка к истине", near_(est / 1e9f, 10.0f, 1.0f));

    const float Rl2 = 1e9f;
    ibB = Ib * Rl2 / (Rb + Rl2); ibS = Ib * Rl2 / (Rs + Rl2);
    est = afeEstimateLeak(ibB, Rb, ibS, Rs);
    printf("       утечка 1 ГОм (грязная плата): оценка %.2f ГОм\n", est / 1e9f);
    chk("сильная утечка оценена верно", near_(est / 1e9f, 1.0f, 0.2f));

    chk("перепутанный порядок резисторов отвергнут",
        !isfinite(afeEstimateLeak(Ib, Rs, Ib, Rb)));
    chk("нулевой ток отвергнут", !isfinite(afeEstimateLeak(Ib, Rb, 0.0f, Rs)));
  }

  printf("\n7) Отбраковка недостоверных серий ДО расчёта тока\n");
  {
    char why[112];
    AfeSeries ok = simulate(2.5f, 0, 1e9f, 1.0f, 30e-6f, 64);
    chk("нормальная серия принята", afeSeriesUsable(ok, why, sizeof(why)));

    AfeSeries few; afeSeriesInit(few); float m2 = 0;
    for (int i = 0; i < 4; i++) afeSeriesAdd(few, 2.5f, m2);
    afeSeriesFinish(few, m2);
    chk("мало отсчётов отвергнуто", !afeSeriesUsable(few, why, sizeof(why)));
    printf("       %s\n", why);

    AfeSeries dead = simulate(0.10f, 0, 1e9f, 1.0f, 30e-6f, 64);
    chk("нет питания платы — отвергнуто", !afeSeriesUsable(dead, why, sizeof(why)));
    printf("       %s\n", why);

    AfeSeries loud = simulate(2.5f, 0, 1e9f, 1.0f, 30e-3f, 64);
    chk("сильный шум отвергнут", !afeSeriesUsable(loud, why, sizeof(why)));
    printf("       %s\n", why);

    // Одиночный выброс при малом СКО — наводка, а не шум.
    // Выброс 0.5 мВ намеренно мал: он НЕ превышает порог «шум > 10 мВ»,
    // то есть ловится именно проверкой формы распределения, а не ширины.
    AfeSeries spike; afeSeriesInit(spike); m2 = 0;
    for (int i = 0; i < 64; i++) afeSeriesAdd(spike, 2.5f + noise(20e-6f), m2);
    afeSeriesAdd(spike, 2.5f + 0.0005f, m2);
    afeSeriesFinish(spike, m2);
    printf("       выброс 0.5 мВ: СКО %.3f мВ (порог шума 10 мВ не превышен),"
           " СКО/MAD = %.2f\n", spike.sd * 1000, spike.sd / spike.mad);
    chk("выброс при малом СКО распознан", !afeSeriesUsable(spike, why, sizeof(why)));
    printf("       %s\n", why);

    // ВЫБРОС В НАЧАЛЕ СЕРИИ. Этот случай добавлен после проверки откатом:
    // возврат к онлайн-накоплению MAD НЕ ронял тест, пока выброс стоял
    // последним. Причина в природе ошибки — схема Уэлфорда меряет отклонение
    // от бегущего среднего, и для РАННЕГО отсчёта это среднее ещё не
    // установилось, поэтому занижение максимально. Наводка по сети приходит
    // в произвольный момент, поэтому проверять надо худший.
    AfeSeries early; afeSeriesInit(early); m2 = 0;
    afeSeriesAdd(early, 2.5f + 0.0005f, m2);
    for (int i = 0; i < 64; i++) afeSeriesAdd(early, 2.5f + noise(20e-6f), m2);
    afeSeriesFinish(early, m2);
    printf("       выброс 0.5 мВ в НАЧАЛЕ: СКО %.3f мВ, СКО/MAD = %.2f\n",
           early.sd * 1000, early.sd / early.mad);
    chk("ранний выброс распознан", !afeSeriesUsable(early, why, sizeof(why)));

    // Шумная, но ИСПРАВНАЯ плата не должна отбраковываться по форме
    AfeSeries noisyOk = simulate(2.5f, 0, 1e9f, 1.0f, 300e-6f, 64);
    printf("       шумная исправная плата: СКО %.3f мВ, СКО/MAD = %.2f\n",
           noisyOk.sd * 1000, noisyOk.sd / noisyOk.mad);
    chk("шумная исправная плата принята", afeSeriesUsable(noisyOk, why, sizeof(why)));
  }

  printf("\n8) Неопределённость измерения тока считается, а не декларируется\n");
  {
    struct { float ib; float wantPct; } t[] = {
      { 1e-12f,  5.1f }, { 10e-12f, 0.8f }, { 100e-12f, 0.6f },
    };
    for (auto& x : t) {
      float dV = x.ib * 1e9f;
      float u = afeIbRelU(dV, 30e-6f, 64, 50e-6f, 0.01f, 0.005f);
      printf("       Ib = %6.1f пА -> dV = %7.3f мВ -> u = %.1f %%\n",
             x.ib * 1e12f, dV * 1000, u * 100);
      chk("совпало с расчётом ib_method.py", near_(u * 100, x.wantPct, 0.2f));
    }
    chk("нулевое падение -> NAN", !isfinite(afeIbRelU(0.0f, 30e-6f, 64, 50e-6f, 0.01f, 0.005f)));
  }

  printf("\n9) Перевод тока в ошибку pH — понятная по месту величина\n");
  {
    struct { const char* n; float ib; float R; float want; } t[] = {
      { "LM358 20 нА на ЭСЛ-63-07 500 МОм", 20e-9f,  500e6f, 169.0f },
      { "LM358 20 нА на ЭСК-10603 80 МОм",  20e-9f,   80e6f,  27.0f },
      { "LMC662 2 пА на 500 МОм",            2e-12f, 500e6f,   0.017f },
    };
    for (auto& x : t) {
      float e = afeErrorInPh(x.ib, x.R);
      printf("       %-36s -> %.3f pH\n", x.n, e);
      chk("расчёт верен", near_(e, x.want, fmaxf(0.5f, x.want * 0.01f)));
    }
    printf("       (169 pH при шкале 0..14 — каскад неработоспособен в принципе,\n");
    printf("        а не «менее точен»: это и есть ответ про LM358 на входе)\n");
  }

  printf("\n10) Ноль резистора и прочие вырожденные входы не роняют модуль\n");
  {
    chk("R = 0 -> NAN",     !isfinite(afeComputeIb(2.5f, 2.6f, 0.0f, 1.0f)));
    chk("R < 0 -> NAN",     !isfinite(afeComputeIb(2.5f, 2.6f, -1e9f, 1.0f)));
    chk("NAN на входе -> NAN", !isfinite(afeComputeIb(NAN, 2.6f, 1e9f, 1.0f)));
    chk("K = 0 трактуется как 1",
        isfinite(afeComputeIb(2.5f, 2.51f, 1e9f, 0.0f)));
    chk("ошибка pH от NAN -> NAN", !isfinite(afeErrorInPh(NAN, 500e6f)));
  }


  printf("\n11) ВХОДНОЙ ШУНТ: чего НЕ исправляет замена микросхемы\n");
  {
    // Замена LM358 на полевой ОУ убирает ток самой микросхемы. Но резистор
    // смещения на плате (нужный биполярному входу, вредный полевому) шунтирует
    // электрод, и ток идёт МИМО микросхемы.
    const float Rser = 100e6f;
    // Верхняя граница различимости: при k >= 0.98 разница тонет в погрешности
    // самих измерений. Для Rser = 100 МОм это шунт около 5 ГОм. Больше метод
    // не разрешает — и честно отвечает "шунта нет" вместо выдуманного числа.
    struct { const char* n; float shunt; } t[] = {
      { "резистор смещения 1 МОм", 1e6f  },
      { "делитель 10 МОм",        10e6f  },
      { "утечка платы 1 ГОм",      1e9f  },
      { "граница метода 4 ГОм",    4e9f  },
    };
    for (auto& x : t) {
      // моделируем: прямое измерение 1.000 В, через Rser — поделенное
      float k = x.shunt / (Rser + x.shunt);
      float est = afeEstimateInputShunt(1.0f, k, Rser);
      printf("       %-26s -> оценка %8.3f ГОм (истина %.3f)\n",
             x.n, est / 1e9f, x.shunt / 1e9f);
      chk("шунт оценён верно", near_(est / 1e6f, x.shunt / 1e6f, x.shunt / 1e6f * 0.1f));
    }
    // Отсутствие шунта распознаётся
    float none = afeEstimateInputShunt(1.0f, 0.999f, Rser);
    chk("отсутствие шунта -> бесконечность", isinf(none));

    // ПРЕДЕЛ МЕТОДА, найденный этим тестом: 10 ГОм при Rser = 100 МОм дают
    // k = 0.990, что выше порога 0.98 — метод отвечает "шунта нет".
    // Это не дефект: такой шунт при электроде 500 МОм ослабляет сигнал на
    // 4.8 %, то есть практически безвреден. Но знать границу надо.
    float far = afeEstimateInputShunt(1.0f, 10e9f / (Rser + 10e9f), Rser);
    printf("       10 ГОм: k = %.4f -> метод отвечает «%s»\n",
           10e9f / (Rser + 10e9f), isinf(far) ? "шунта нет" : "шунт есть");
    chk("выше предела метод не выдумывает число", isinf(far));
    printf("       (для различения больших шунтов нужен Rser покрупнее:\n");
    printf("        при Rser = 1 ГОм граница сдвигается к 50 ГОм)\n");
    float big = afeEstimateInputShunt(1.0f, 10e9f / (1e9f + 10e9f), 1e9f);
    printf("       с Rser = 1 ГОм: оценка %.1f ГОм\n", big / 1e9f);
    chk("с крупным Rser 10 ГОм различимы", near_(big / 1e9f, 10.0f, 1.0f));

    // Пригодность для конкретного электрода
    char why[112];
    chk("1 МОм при электроде 500 МОм — негоден",
        !afeInputShuntAcceptable(1e6f, 500e6f, why, sizeof(why)));
    printf("       %s\n", why);
    chk("10 ГОм при электроде 500 МОм — годен",
        afeInputShuntAcceptable(10e9f, 500e6f, why, sizeof(why)));
    printf("       %s\n", why);
    chk("отсутствие шунта — годен",
        afeInputShuntAcceptable(INFINITY, 500e6f, why, sizeof(why)));

    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ: ослабление требования с 10x до 0.1x тест не
    // ронял — проверялись только явно плохой (1 МОм) и явно хороший (10 ГОм)
    // случаи. Нужен промежуток: шунт БОЛЬШЕ сопротивления электрода, но не
    // на порядок. Именно там проходит граница приёмки.
    struct { float shunt; bool want; const char* note; } g[] = {
      {  500e6f, false, "равен электроду: ослабление 50 %"   },
      { 2500e6f, false, "5x: ослабление 17 %"                },
      { 5000e6f,  true, "10x: ослабление 9 % — граница"      },
      {   50e9f,  true, "100x: ослабление 1 %"               },
    };
    for (auto& x : g) {
      bool ok = afeInputShuntAcceptable(x.shunt, 500e6f, why, sizeof(why));
      printf("       шунт %6.1f ГОм (%-30s) -> %s\n",
             x.shunt / 1e9f, x.note, ok ? "годен" : "негоден");
      chk("вердикт по запасу верен", ok == x.want);
    }
    printf("       (проверяется прозвонкой ДО пайки: между жилой BNC и землёй\n");
    printf("        должен быть ОБРЫВ. Иначе резистор выпаять вместе с LM358)\n");
  }

  printf("\n12) Вырожденные входы проверки шунта\n");
  {
    chk("нулевое опорное -> NAN", !isfinite(afeEstimateInputShunt(0.0f, 0.5f, 100e6f)));
    chk("R = 0 -> NAN", !isfinite(afeEstimateInputShunt(1.0f, 0.5f, 0.0f)));
    chk("NAN на входе -> NAN", !isfinite(afeEstimateInputShunt(NAN, 0.5f, 100e6f)));
    chk("отрицательное отношение -> NAN",
        !isfinite(afeEstimateInputShunt(1.0f, -0.5f, 100e6f)));
    char why[112];
    chk("нулевое сопротивление электрода отвергнуто",
        !afeInputShuntAcceptable(1e9f, 0.0f, why, sizeof(why)));
    chk("неизмеренный шунт не считается годным",
        !afeInputShuntAcceptable(NAN, 500e6f, why, sizeof(why)));
  }

  printf("\n=== ИТОГО: %s (провалов %d) ===\n",
         fails ? "ЕСТЬ ПРОВАЛЫ" : "ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ", fails);
  return fails ? 1 : 0;
}
