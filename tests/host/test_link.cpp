// [build6.00] Протокол на объединённый узел: приоритеты команд и watchdog БП.
// Проверяется поведение в опасных сценариях, а не «функции вызываются».
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <string>
using String = std::string;
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}
static uint32_t nowMs=100000;
static uint32_t millis(){return nowMs;}

#include "../../firmware/main/node_link.h"
#include "../../firmware/node/psu_deadman.h"

int main(){
  char err[48];
  printf("=== BUILD6 ПРОТОКОЛ И АВТОНОМНАЯ ЗАЩИТА БП ===\n\n");

  printf("1) Иерархия рангов задана однозначно\n");
  {
    chk("estop БП — безопасность",   nopRank(NOP_ESTOP_PSU)==RANK_SAFETY);
    chk("стоп насосов — безопасность",nopRank(NOP_PUMP_STOP_ALL)==RANK_SAFETY);
    chk("выключить выход — безопасность",nopRank(NOP_PSU_OUTPUT_OFF)==RANK_SAFETY);
    chk("уставка V — управление",    nopRank(NOP_PSU_SET_V)==RANK_CONTROL);
    chk("включить выход — управление",nopRank(NOP_PSU_OUTPUT_ON)==RANK_CONTROL);
    chk("пуск насоса — рутина",      nopRank(NOP_PUMP_TEST)==RANK_ROUTINE);
    chk("SAFETY < CONTROL < ROUTINE", RANK_SAFETY<RANK_CONTROL && RANK_CONTROL<RANK_ROUTINE);
  }

  printf("\n2) ГЛАВНОЕ: аварийная команда обгоняет очередь\n");
  {
    nlInit();
    nlEnqueue(NOP_PUMP_TEST,0,5,0,0,0,0,false,err,sizeof(err));
    nlEnqueue(NOP_PSU_SET_V,0,0,0,0,0,12.0f,false,err,sizeof(err));
    chk("две команды в очереди", nlDepth()==2);
    String f1=nlAckFragment();
    chk("первой идёт уставка БП (ранг выше пуска)", f1.find("psu_set_v")!=String::npos);
    uint32_t eid=nlEnqueue(NOP_ESTOP_PSU,0,0,0,0,0,0,true,err,sizeof(err));
    chk("estop принят даже при идущем опыте", eid!=0);
    String f2=nlAckFragment();
    chk("estop вытеснил всё", f2.find("estop_psu")!=String::npos);
    chk("разрешительные сняты", nlDepth()==1);
    printf("       (иначе после аварийного стопа прилетела бы уставка\n");
    printf("        и снова подала напряжение)\n");
  }

  printf("\n3) Уставки БП: пределы и защита от NaN\n");
  {
    nlInit();
    nlEnqueue(NOP_PSU_SET_V,0,0,0,0,0,999.0f,false,err,sizeof(err));
    chk("напряжение ограничено 30 В", nlAckFragment().find("30.0000")!=String::npos);
    nlInit();
    nlEnqueue(NOP_PSU_SET_I,0,0,0,0,0,-5.0f,false,err,sizeof(err));
    chk("ток не отрицателен", nlAckFragment().find("0.0000")!=String::npos);
    nlInit();
    chk("NaN отвергнут", nlEnqueue(NOP_PSU_SET_V,0,0,0,0,0,NAN,false,err,sizeof(err))==0);
    chk("причина названа", strcmp(err,"setpoint not finite")==0);
    printf("       (NaN прошёл бы клампы и ушёл прямо в SCPI-команду)\n");
  }

  printf("\n4) Гейт опыта: рутина блокируется, безопасность — нет\n");
  {
    nlInit();
    chk("пуск насоса при опыте отклонён",
        nlEnqueue(NOP_PUMP_TEST,0,5,0,0,0,0,true,err,sizeof(err))==0);
    chk("тара при опыте отклонена",
        nlEnqueue(NOP_TARE,0,0,0,0,0,0,true,err,sizeof(err))==0);
    chk("стоп насосов при опыте ПРИНЯТ",
        nlEnqueue(NOP_PUMP_STOP_ALL,0,0,0,0,0,0,true,err,sizeof(err))!=0);
    chk("уставка БП при опыте принята (штатное ведение)",
        nlEnqueue(NOP_PSU_SET_V,0,0,0,0,0,5.0f,true,err,sizeof(err))!=0);
  }

  printf("\n5) TTL: аварийные не стареют\n");
  {
    nlInit();
    nlEnqueue(NOP_PSU_SET_V,0,0,0,0,0,5.0f,false,err,sizeof(err));
    nlEnqueue(NOP_ESTOP_PSU,0,0,0,0,0,0,false,err,sizeof(err));
    nowMs += NL_TTL_MS+1;
    nlExpire();
    chk("уставка просрочена и снята", nlDepth()==1);
    chk("estop остался", nlAckFragment().find("estop_psu")!=String::npos);
    nowMs = 100000;
  }

  printf("\n6) WATCHDOG P-04: узел снимает напряжение сам\n");
  {
    dmReset(); nowMs=100000;
    dmFeed(nowMs);
    chk("связь есть — тревоги нет", !dmEvaluate(nowMs,true));
    nowMs += 3100;
    chk("3.1 с молчания — предупреждение", !dmEvaluate(nowMs,true) && dm.state==DM_WARN);
    nowMs += 2000;   // итого 5.1 с
    chk("5.1 с — СРАБАТЫВАНИЕ", dmEvaluate(nowMs,true));
    chk("состояние TRIPPED", dm.state==DM_TRIPPED);
    printf("       (при 1 А за 5 с пройдёт 5 Кл ~ 0.026 ммоль NaOH —\n");
    printf("        пренебрежимо, тогда как 30-60 с дают газовыделение)\n");
  }

  printf("\n7) После аварии выход НЕ включается сам\n");
  {
    dmConfirmTripped();
    chk("состояние LOCKED", dm.state==DM_LOCKED);
    chk("включение запрещено", !dmOutputAllowed());
    dmFeed(nowMs);                       // связь восстановилась
    chk("связь есть, но блокировка держится", !dmOutputAllowed());
    printf("       (оператор может быть у разобранной ячейки)\n");
    dmRelease();
    chk("после явной команды разрешено", dmOutputAllowed());
  }

  printf("\n8) Узел загрузился при работающем БП\n");
  {
    dmReset();
    chk("выход выключен — не авария", !dmEvaluate(200000,false));
    dmReset();
    chk("выход ПОД ТОКОМ, главного не видели — снимаем", dmEvaluate(200000,true));
    printf("       (перезагрузка узла при включённом выходе)\n");
  }

  printf("\n9) Обратный отсчёт для оператора\n");
  {
    dmReset(); nowMs=100000; dmFeed(nowMs);
    chk("сразу после кадра — полный запас", dmMsToTrip(nowMs)==PSU_DEADMAN_MS);
    chk("через 2 с осталось 3 с", dmMsToTrip(nowMs+2000)==3000);
    chk("после порога — ноль", dmMsToTrip(nowMs+6000)==0);
  }

  printf("\n10) Двойное нажатие и переполнение\n");
  {
    nlInit();
    chk("первый пуск принят", nlEnqueue(NOP_PUMP_TEST,1,5,0,0,0,0,false,err,sizeof(err))!=0);
    chk("повтор отклонён", nlEnqueue(NOP_PUMP_TEST,1,5,0,0,0,0,false,err,sizeof(err))==0);
    chk("другой насос можно", nlEnqueue(NOP_PUMP_TEST,2,5,0,0,0,0,false,err,sizeof(err))!=0);
    int acc=0;
    for(int i=0;i<NL_QUEUE_MAX+3;i++)
      if(nlEnqueue(NOP_ESTOP_PSU,0,0,0,0,0,0,false,err,sizeof(err))) acc++;
    chk("очередь не переполняется молча", strcmp(err,"queue full")==0);
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
