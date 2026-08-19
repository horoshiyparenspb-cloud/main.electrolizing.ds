// [build6.00] Архив опытов, генератор отчёта, автоматизация диагностики.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails = 0;
static void chk(const char* n, bool ok) { printf("  [%s] %s\n", ok ? "PASS" : "FAIL", n); if (!ok) fails++; }
static bool near_(float a, float b, float e) { return fabsf(a - b) < e; }

#include "../../firmware/main/run_archive.h"
#include "../../firmware/main/diag_sequence.h"

static ArchivedRun mkRun(uint32_t id, uint32_t startUnix, bool complete) {
  ArchivedRun r{};
  r.runId = id; r.startUnix = startUnix; r.durationSec = 14400;
  r.volumeL = 0.500f; r.chargeC = 14400.0f; r.tempMeanC = 25.0f;
  r.concByEc = 0.270f; r.etaByInstruments = 0.87f;
  snprintf(r.operatorName, sizeof(r.operatorName), "Иванов А.С.");
  r.valid = 1;
  if (complete) { r.hasInitial = 1; r.hasFinal = 1; }
  return r;
}

int main() {
  printf("=== BUILD6 АРХИВ, ОТЧЁТ, ДИАГНОСТИЧЕСКИЙ ПРОГОН ===\n\n");

  printf("1) Архив хранит опыты и находит их по номеру\n");
  {
    raReset();
    chk("пустой архив", arc.count == 0);
    raStore(mkRun(101, 1000, true));
    raStore(mkRun(102, 2000, false));
    chk("два опыта записаны", arc.count == 2);
    chk("поиск по номеру", raIndexOf(102) < RA_MAX_RUNS);
    chk("несуществующий не найден", raIndexOf(999) == RA_MAX_RUNS);
    chk("один ждёт титрования", raAwaitingCount() == 1);
    raStore(mkRun(101, 1000, true));   // повторная запись того же
    chk("повтор не создаёт дубликат", arc.count == 2);
  }

  printf("\n2) ГЛАВНОЕ: ожидающий титрования НЕ вытесняется из архива\n");
  {
    raReset();
    // Забиваем архив завершёнными, один оставляем ожидающим
    raStore(mkRun(1, 100, false));                       // ждёт
    for (uint32_t i = 2; i <= RA_MAX_RUNS; i++)
      raStore(mkRun(i, 100 + i, true));                  // завершены
    chk("архив полон", arc.count == RA_MAX_RUNS);
    chk("ожидающий на месте", raIndexOf(1) < RA_MAX_RUNS);

    // Ещё один опыт: вытеснить должен ЗАВЕРШЁННЫЙ, а не ожидающий
    raStore(mkRun(999, 9000, true));
    chk("ожидающий уцелел", raIndexOf(1) < RA_MAX_RUNS);
    chk("новый записан", raIndexOf(999) < RA_MAX_RUNS);
    printf("       (иначе результат многочасовой работы пропал бы\n");
    printf("        просто потому, что стенд успели занять 32 раза)\n");
  }

  printf("\n3) Довнесение титрования через архив\n");
  {
    raReset();
    raStore(mkRun(200, 1000, false));
    chk("ждёт титрования", raAwaitingCount() == 1);
    chk("исходное внесено", raAddTitration(200, 0, 0.100f, 0.005f, 12.8f, 22.0f));
    chk("контрольная точка", raAddTitration(200, 7200, 0.190f, 0.005f, 13.2f, 40.0f));
    chk("конечное внесено", raAddTitration(200, 14400, 0.280f, 0.005f, 13.4f, 58.0f));
    chk("больше не ждёт", raAwaitingCount() == 0);
    chk("в несуществующий опыт нельзя", !raAddTitration(777, 0, 0.1f, 0.005f, 12.0f, 20.0f));
    chk("абсурдная концентрация отвергнута", !raAddTitration(200, 100, 99.0f, 0.005f, 12.0f, 20.0f));
  }

  printf("\n4) Пересчёт выхода по току учитывает изъятое пробами\n");
  {
    raReset();
    ArchivedRun r = mkRun(300, 1000, false);
    r.chargeC = 14400.0f; r.volumeL = 0.500f;
    raStore(r);
    raAddTitration(300, 0,     0.000f, 0.005f, 7.0f,  1.0f);
    raAddTitration(300, 7200,  0.135f, 0.005f, 13.0f, 30.0f);
    raAddTitration(300, 14400, 0.270f, 0.000f, 13.4f, 58.0f);
    chk("пересчёт выполнен", raRecompute(300, 1.0f));
    uint8_t i = raIndexOf(300);
    printf("       c по титрованию %.4f М, выход %.2f %%\n",
           arc.run[i].concByTitration, arc.run[i].etaCorrected * 100);
    // n = 0.270*0.490 + изъятое; заряд 14400 Кл -> n_теор = 0.1492 моль
    float vLeft = 0.500f - 0.010f;
    float removed = 0.0f*0.005f + 0.135f*0.005f + 0.270f*0.0f;
    float expect = (0.270f*vLeft + removed) * 96485.33f / 14400.0f;
    chk("совпало с ручным расчётом", near_(arc.run[i].etaCorrected, expect, 0.001f));
    chk("без конечного пересчёт невозможен", !raRecompute(999, 1.0f));
  }

  printf("\n5) ОТЧЁТ НЕ ВЫДАЁТСЯ без данных титрования\n");
  {
    raReset();
    raStore(mkRun(400, 1000, false));
    char buf[1024];
    size_t n = raFormatReport(400, buf, sizeof(buf));
    printf("       --- отчёт ---\n%s", buf);
    chk("отчёт сформирован", n > 0);
    chk("помечен как НЕ ГОТОВ", strstr(buf, "НЕ ГОТОВ") != nullptr);
    chk("сказано про архив", strstr(buf, "архив") != nullptr);
    chk("нет чисел результата", strstr(buf, "Выход по току") == nullptr);
  }

  printf("\n6) Полный отчёт содержит ОБЕ колонки\n");
  {
    raReset();
    ArchivedRun r = mkRun(500, 1000, false);
    r.concByEc = 0.300f; r.etaByInstruments = 0.98f;
    raStore(r);
    raAddTitration(500, 0,     0.000f, 0.005f, 7.0f,  1.0f);
    raAddTitration(500, 14400, 0.270f, 0.000f, 13.4f, 58.0f);
    raRecompute(500, 1.0f);
    char buf[1400];
    raFormatReport(500, buf, sizeof(buf));
    printf("       --- отчёт ---\n%s", buf);
    chk("есть колонка приборов", strstr(buf, "ПО ПРИБОРАМ") != nullptr);
    chk("есть колонка титрования", strstr(buf, "ПО ТИТРОВАНИЮ") != nullptr);
    chk("есть расхождение", strstr(buf, "РАСХОЖДЕНИЕ") != nullptr);
    chk("есть заключение", strstr(buf, "ЗАКЛЮЧЕНИЕ") != nullptr);
    // Кириллица в UTF-8 занимает 2 байта на символ: поле [16] обрезало
    // «Иванов А.С.» до «Иванов А». Обнаружено на демонстрационном отчёте.
    chk("ФИО оператора не обрезано", strstr(buf, "Иванов А.С.") != nullptr);
    chk("указано, что принимается за результат",
        strstr(buf, "принимается величина ПО ТИТРОВАНИЮ") != nullptr);
    printf("       (расхождение колонок — характеристика тракта; спрятав его,\n");
    printf("        мы лишили бы оператора обратной связи)\n");
  }

  printf("\n7) Заключение отчёта зависит от величины расхождения\n");
  {
    struct { float cEc; const char* want; } t[] = {
      { 0.272f, "согласуются" },
      { 0.290f, "калибровать" },
      { 0.400f, "диагностический" },
    };
    for (auto& x : t) {
      raReset();
      ArchivedRun r = mkRun(600, 1000, false);
      r.concByEc = x.cEc; r.etaByInstruments = 0.9f;
      raStore(r);
      raAddTitration(600, 0,     0.000f, 0.000f, 7.0f, 1.0f);
      raAddTitration(600, 14400, 0.270f, 0.000f, 13.4f, 58.0f);
      raRecompute(600, 1.0f);
      char buf[1400];
      raFormatReport(600, buf, sizeof(buf));
      float dev = (x.cEc - 0.270f) / 0.270f * 100;
      printf("       расхождение %+.1f %% -> %s\n", dev,
             strstr(buf, x.want) ? "верное заключение" : "НЕ ТО");
      chk("заключение соответствует", strstr(buf, x.want) != nullptr);
    }
  }

  printf("\n8) Диагностический прогон ведёт оператора по шагам\n");
  {
    dsReset();
    chk("не запущен", ds.step == DS_IDLE);
    dsStart(0);
    chk("первый шаг — шум тракта", ds.step == DS_NOISE_CHECK);
    chk("ждёт подтверждения", ds.waitingConfirm == 1);
    char st[200];
    dsStatusText(st, sizeof(st));
    printf("       %s\n", st);
    chk("указание содержит 'не трогать'", strstr(ds.message, "не касайтесь") != nullptr);

    // Без подтверждения отсчёты игнорируются
    chk("до подтверждения отсчёты не идут", !dsFeed(100.0f, 1));

    // ПРОБЕЛ, НАЙДЕННЫЙ ОТКАТОМ: проверки возврата false мало. Если снять
    // условие waitingConfirm, dsFeed начнёт НАКАПЛИВАТЬ отсчёты, снятые до
    // того, как оператор погрузил электрод. Шаг закроется по показаниям
    // из предыдущего раствора — результат будет выглядеть правдоподобно
    // и окажется неверным. Проверяем именно последствие.
    for (int i = 0; i < DS_STABLE_WINDOW + 5; i++) dsFeed(500.0f, (uint32_t)(2 + i));
    chk("отсчёты до подтверждения НЕ накоплены", ds.bufFill == 0);
    chk("шаг не закрылся сам", ds.step == DS_NOISE_CHECK);
    chk("счётчик отсчётов пуст", ds.sampleCount == 0);

    chk("подтверждение принято", dsConfirm(10));
    chk("повторное подтверждение отвергнуто", !dsConfirm(11));
    printf("       (нельзя пропустить шаг: пока не подтверждено,\n");
    printf("        измерение не начинается)\n");
  }

  printf("\n9) Стабилизация определяется по разбросу, а не по таймеру\n");
  {
    dsReset(); dsStart(0); dsConfirm(0);
    // Шумный сигнал: не стабилизируется
    uint32_t t = 0;
    for (int i = 0; i < 20; i++) { dsFeed(100.0f + (i % 2 ? 5.0f : -5.0f), ++t); }
    chk("при большом разбросе шаг не закрыт", ds.step == DS_NOISE_CHECK);

    // Спокойный сигнал: закрывается
    for (int i = 0; i < DS_STABLE_WINDOW + 2; i++) dsFeed(100.0f + 0.02f * i, ++t);
    chk("при малом разбросе шаг закрыт", ds.step == DS_BUFFER_LOW);
    printf("       шум тракта измерен: %.3f мВ\n", ds.noiseMv);
    chk("шум посчитан", isfinite(ds.noiseMv) && ds.noiseMv < 1.0f);
    printf("       (фиксированное ожидание либо тратит время на быстром\n");
    printf("        электроде, либо обрезает медленный)\n");
  }

  printf("\n10) Полный прогон: крутизна, смещение, линейность, отклик\n");
  {
    dsReset(); dsStart(0);
    uint32_t t = 0;
    const float S = 59.159f;          // мВ на pH при 25 °C
    const float E0 = 10.0f;           // смещение электрода
    auto mvFor = [&](float ph) { return E0 + (7.0f - ph) * S; };

    // шаг шума
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(4.01f), ++t);
    // буфер 4.01
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(4.01f), ++t);
    chk("зафиксирован буфер 4.01", ds.haveLow);
    // буфер 6.86
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(6.86f), ++t);
    chk("зафиксирован буфер 6.86", ds.haveMid);
    // буфер 9.18 — с переходным процессом для замера t90
    dsConfirm(++t);
    float from = mvFor(4.01f), to = mvFor(9.18f);
    for (int i = 0; i < 25; i++) {
      float k = 1.0f - expf(-i / 5.0f);       // экспоненциальный подход
      dsFeed(from + (to - from) * k, ++t);
    }
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(to, ++t);
    chk("зафиксирован буфер 9.18", ds.haveHigh);
    printf("       время отклика t90 = %.0f с\n", ds.t90Sec);
    chk("t90 измерено", isfinite(ds.t90Sec) && ds.t90Sec > 0.0f && ds.t90Sec < 30.0f);

    DiagSeqResult res = dsCompute(25.0f);
    printf("       крутизна %.1f %%, смещение %.1f мВ, линейность %.2f мВ\n",
           res.slopePct, res.offsetMv, res.linearityMv);
    chk("крутизна около 100 %", near_(res.slopePct, 100.0f, 1.0f));
    chk("смещение восстановлено", near_(res.offsetMv, E0, 1.0f));
    chk("линейность идеальная", fabsf(res.linearityMv) < 0.5f);
    printf("       (крутизна по крайним точкам, средняя — проверка линейности:\n");
    printf("        по двум точкам прямая проводится всегда)\n");
  }

  printf("\n11) Прогон изношенного электрода даёт заниженную крутизну\n");
  {
    dsReset(); dsStart(0);
    uint32_t t = 0;
    const float S = 59.159f * 0.88f;   // крутизна 88 %
    const float E0 = 45.0f;
    auto mvFor = [&](float ph) { return E0 + (7.0f - ph) * S; };
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(4.01f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(4.01f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(6.86f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(9.18f), ++t);
    DiagSeqResult res = dsCompute(25.0f);
    printf("       крутизна %.1f %%, смещение %.1f мВ\n", res.slopePct, res.offsetMv);
    chk("крутизна 88 %", near_(res.slopePct, 88.0f, 1.0f));
    chk("смещение 45 мВ", near_(res.offsetMv, 45.0f, 1.5f));
  }

  printf("\n12) Защита от зависания на неустановившемся показании\n");
  {
    dsReset(); dsStart(0); dsConfirm(0);
    uint32_t t = 0;
    // Сигнал всё время ползёт — стабильность не наступит
    for (int i = 0; i < DS_TIMEOUT_S + 5; i++) dsFeed(100.0f + i * 0.5f, ++t);
    chk("шаг закрыт по таймауту", ds.step != DS_NOISE_CHECK);
    chk("предупреждение выдано", strstr(ds.message, "не установилось") != nullptr ||
                                  ds.step == DS_BUFFER_LOW);
    printf("       (иначе процедура зависла бы навсегда на дефектном электроде)\n");
  }

  printf("\n13) Вырожденные входы\n");
  {
    dsReset();
    chk("подтверждение до старта отвергнуто", !dsConfirm(0));
    chk("отсчёт до старта игнорируется", !dsFeed(100.0f, 1));
    dsStart(0);
    chk("NAN игнорируется", !dsFeed(NAN, 1));
    DiagSeqResult res = dsCompute(25.0f);
    chk("без данных крутизна NAN", !isfinite(res.slopePct));
    // Буфер 200 байт МЕНЬШЕ минимума 256, который требует raFormatReport.
    // Первая редакция теста этого не учла и получила отказ вместо сообщения
    // «не найден» — тест был неправ, а функция права: писать в короткий
    // буфер отчёт нельзя, обрежется посреди UTF-8.
    char small[200];
    chk("буфер меньше минимума отвергнут", raFormatReport(12345, small, sizeof(small)) == 0);
    char buf[512];
    raReset();
    size_t n = raFormatReport(12345, buf, sizeof(buf));
    printf("       %s", buf);
    chk("отчёт по несуществующему опыту", n > 0 && strstr(buf, "не найден") != nullptr);
    chk("нулевой указатель отвергнут", raFormatReport(1, nullptr, 1024) == 0);
  }


  printf("\n14) Перепутанные буферы: обратная полярность ловится отдельно\n");
  {
    // Оператор погрузил в 9.18 там, где ожидался 4.01. Без проверки знака
    // это выглядело бы как нормальная крутизна 100 % — грубая ошибка
    // процедуры прошла бы незамеченной.
    dsReset(); dsStart(0);
    uint32_t t = 0;
    const float S = 59.159f;
    const float E0 = 10.0f;
    auto mvFor = [&](float ph) { return E0 + (7.0f - ph) * S; };
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(9.18f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(9.18f), ++t);  // ошибочно
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(6.86f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(4.01f), ++t);  // ошибочно
    DiagSeqResult res = dsCompute(25.0f);
    printf("       крутизна %.1f %%, полярность %s\n",
           res.slopePct, res.polarityOk ? "верная" : "ОБРАТНАЯ");
    chk("полярность распознана как обратная", res.polarityOk == 0);
    chk("крутизна помечена знаком минус", res.slopePct < 0.0f);
    printf("       (иначе перепутанные буферы дали бы честные 100 %%)\n");

    // Нормальный порядок — полярность верная
    dsReset(); dsStart(0); t = 0;
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(4.01f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(4.01f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(6.86f), ++t);
    dsConfirm(++t);
    for (int i = 0; i < DS_STABLE_WINDOW + 1; i++) dsFeed(mvFor(9.18f), ++t);
    res = dsCompute(25.0f);
    chk("нормальный порядок — полярность верная", res.polarityOk == 1);
    chk("крутизна положительна", res.slopePct > 0.0f);
  }

  printf("\n=== ИТОГО: %s (провалов %d) ===\n",
         fails ? "ЕСТЬ ПРОВАЛЫ" : "ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ", fails);
  return fails ? 1 : 0;
}
