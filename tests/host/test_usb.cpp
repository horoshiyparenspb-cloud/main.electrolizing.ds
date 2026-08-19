// [build6.00] Логика транспорта USB CDC: таймауты, дисциплина «одна команда
// за раз», связка транспорт <-> разбор. Работа с железом здесь не проверяется —
// только решения, которые можно проверить без платы.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}
static bool near_(float a,float b,float e=1e-3f){return fabsf(a-b)<e;}

#include "../../firmware/node/psu_scpi.h"

// Изолированная копия состояния транспорта (ARDUINO-часть требует железа)
static bool     puCdcReady=false, puAwaiting=false;
static uint32_t puSentMs=0;
#define PSU_REPLY_TIMEOUT_MS 2000
static bool puReplyTimedOut(uint32_t nowMs){
  return puAwaiting && (nowMs-puSentMs)>PSU_REPLY_TIMEOUT_MS;
}
static bool puCanSend(){ return puCdcReady && !puAwaiting; }

int main(){
  printf("=== BUILD6 ТРАНСПОРТ USB CDC ===\n\n");

  printf("1) Дисциплина «одна команда за раз»\n");
  {
    puCdcReady=true; puAwaiting=false;
    chk("готов принять команду", puCanSend());
    puAwaiting=true;                       // ждём ответа
    chk("пока ждём ответ — не шлём", !puCanSend());
    puAwaiting=false;
    chk("ответ получен — снова готов", puCanSend());
    puCdcReady=false;
    chk("CDC не открыт — не шлём", !puCanSend());
    printf("       (OWON SPE не терпит конвейера запросов)\n");
  }

  printf("\n2) ГЛАВНОЕ: таймаут освобождает очередь\n");
  {
    puCdcReady=true; puAwaiting=true; puSentMs=100000;
    chk("сразу — не таймаут", !puReplyTimedOut(100000));
    chk("через 1 с — ещё ждём", !puReplyTimedOut(101000));
    chk("через 2.1 с — таймаут", puReplyTimedOut(102100));
    printf("       (без таймаута зависший запрос остановил бы опрос БП\n");
    printf("        навсегда, а телеметрия продолжала бы идти со старыми\n");
    printf("        значениями — оператор не заметил бы разницы)\n");
  }

  printf("\n3) Ответа ждём только на команды с '?'\n");
  {
    chk("MEAS:ALL:INFO? — ждём", psuExpectsResponse("MEAS:ALL:INFO?"));
    chk("OUTP? — ждём",          psuExpectsResponse("OUTP?"));
    chk("VOLT 5.000 — НЕ ждём", !psuExpectsResponse("VOLT 5.000"));
    chk("OUTP OFF — НЕ ждём",   !psuExpectsResponse("OUTP OFF"));
    printf("       (ожидание ответа на уставку заблокировало бы очередь\n");
    printf("        на весь таймаут — 2 с простоя на каждую команду)\n");
  }

  printf("\n4) Связка транспорт -> разбор: полный кадр\n");
  {
    // строка, какую реально отдаёт прибор
    PsuReading r=psuParseAllInfo("12.005,0.998,11.981,OFF,OFF,OFF,2");
    chk("разобрано", r.valid);
    chk("напряжение", near_(r.volt,12.005f));
    chk("ток", near_(r.curr,0.998f));
    chk("режим CC", r.mode==PSU_CC);
    printf("       U=%.3f В I=%.3f А P=%.3f Вт режим %s\n",
           r.volt,r.curr,r.power,PSU_MODE_NAME[r.mode]);
    printf("       (CC при электролизе — норма: ток задаёт скорость реакции)\n");
  }

  printf("\n5) Режим STBY означает снятое напряжение\n");
  {
    PsuReading r=psuParseAllInfo("0.000,0.000,0.000,OFF,OFF,OFF,0");
    chk("режим STBY", r.mode==PSU_STBY);
    chk("данные валидны", r.valid);
    printf("       (по этому признаку узел корректирует своё представление\n");
    printf("        о состоянии выхода, даже если команду не он подавал)\n");
  }

  printf("\n6) Опознание прибора\n");
  {
    chk("OWON в ответе", psuIsIdnLine("OWON,SPE6103,2043210,V1.5.0"));
    chk("SPE в ответе",  psuIsIdnLine("SPE3051"));
    chk("чужой прибор",  !psuIsIdnLine("KEYSIGHT,E3631A"));
    chk("пустая строка", !psuIsIdnLine(""));
  }

  printf("\n7) Последовательность опроса\n");
  {
    // MEAS:ALL:INFO? первым — даёт V, I, P и аварии одним запросом
    chk("первым MEAS:ALL:INFO?", !strcmp(psuPollStep(0),"MEAS:ALL:INFO?"));
    chk("цикл замыкается", !strcmp(psuPollStep(PSU_POLL_COUNT),"MEAS:ALL:INFO?"));
    printf("       шаги:");
    for(uint8_t i=0;i<PSU_POLL_COUNT;i++) printf(" %s",psuPollStep(i));
    printf("\n       (4 запроса вместо 6: MEAS:ALL:INFO? заменяет три)\n");
  }

  printf("\n8) Уставки: последний рубеж перед прибором\n");
  {
    char c[40];
    chk("норма", psuBuildSetVolt(12.5f,c,sizeof(c)) && !strcmp(c,"VOLT 12.500"));
    chk("выше предела -> 30 В", psuBuildSetVolt(50.0f,c,sizeof(c)) && !strcmp(c,"VOLT 30.000"));
    chk("NaN не уходит в прибор", !psuBuildSetVolt(NAN,c,sizeof(c)));
    printf("       ('VOLT nan' прибор истолковал бы непредсказуемо)\n");
  }

  printf("\n9) Сверка с INA226\n");
  {
    chk("расхождение 10%% -> тревога",
        psuDiscrepancyAlarm(psuCurrentDiscrepancyPct(1.000f,1.100f)));
    chk("совпадение -> нет",
        !psuDiscrepancyAlarm(psuCurrentDiscrepancyPct(1.000f,1.002f)));
    chk("малый ток -> сверка невозможна",
        std::isnan(psuCurrentDiscrepancyPct(0.005f,0.5f)));
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
