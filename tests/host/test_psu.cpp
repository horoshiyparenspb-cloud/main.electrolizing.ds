// [build6.00] Драйвер БП OWON SPE и исполнитель команд узла.
// Формат MEAS:ALL:INFO? добыт на реальном приборе в Build 5 — здесь он
// зафиксирован тестами, чтобы не потеряться при переписывании.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}
static bool near_(float a,float b,float e=1e-3f){return fabsf(a-b)<e;}

#include "../../firmware/node/psu_scpi.h"
#include "../../firmware/node/cmd_exec.h"

int main(){
  printf("=== BUILD6 ДРАЙВЕР БП И ИСПОЛНИТЕЛЬ КОМАНД ===\n\n");

  printf("1) РЕАЛЬНЫЙ ответ OWON SPE (замер на приборе)\n");
  {
    PsuReading r=psuParseAllInfo("5.010,0.000,0.000,OFF,OFF,OFF,1");
    chk("разбор удался", r.valid);
    chk("напряжение 5.010 В", near_(r.volt,5.010f));
    chk("ток 0", near_(r.curr,0.0f));
    chk("режим CV", r.mode==PSU_CV);
    chk("аварий нет", !r.faultOV && !r.faultOC && !r.faultOT);
    printf("       V=%.3f I=%.3f P=%.3f mode=%s\n",r.volt,r.curr,r.power,PSU_MODE_NAME[r.mode]);
  }

  printf("\n2) Режимы стабилизации\n");
  {
    chk("0 -> STBY", psuParseAllInfo("0,0,0,OFF,OFF,OFF,0").mode==PSU_STBY);
    chk("1 -> CV",   psuParseAllInfo("5,1,5,OFF,OFF,OFF,1").mode==PSU_CV);
    chk("2 -> CC",   psuParseAllInfo("5,1,5,OFF,OFF,OFF,2").mode==PSU_CC);
    chk("3 -> FAIL", psuParseAllInfo("0,0,0,OFF,OFF,OFF,3").mode==PSU_FAIL);
    printf("       (CC при электролизе — норма: ток задаёт скорость реакции)\n");
  }

  printf("\n3) Аварии БП распознаются\n");
  {
    PsuReading r=psuParseAllInfo("31.5,0.1,3.1,ON,OFF,ON,3");
    chk("перенапряжение", r.faultOV);
    chk("перегрев", r.faultOT);
    chk("перегрузка по току — нет", !r.faultOC);
    chk("режим FAIL", r.mode==PSU_FAIL);
    chk("формат '1' тоже флаг", psuParseAllInfo("5,1,5,1,0,0,1").faultOV);
    printf("       (по этим полям принимается решение о блокировке)\n");
  }

  printf("\n4) ГЛАВНОЕ: обрыв связи != нулевые показания\n");
  {
    chk("пустая строка невалидна", !psuParseAllInfo("").valid);
    chk("nullptr невалиден", !psuParseAllInfo(nullptr).valid);
    PsuReading part=psuParseAllInfo("5.010,0.000");
    chk("обрезанный ответ невалиден", !part.valid);
    printf("       полей распознано: %u (нужно >=3)\n",part.fields);
    printf("       (иначе оператор увидел бы 'ток 0' вместо 'нет связи')\n");
    chk("мусор невалиден", !psuParseAllInfo("error").valid);
  }

  printf("\n5) Сборка команд: NaN не должен дойти до прибора\n");
  {
    char c[32];
    chk("12.5 В", psuBuildSetVolt(12.5f,c,sizeof(c)) && !strcmp(c,"VOLT 12.500"));
    chk("выше предела -> 30 В", psuBuildSetVolt(999,c,sizeof(c)) && !strcmp(c,"VOLT 30.000"));
    chk("отрицательное -> 0", psuBuildSetVolt(-5,c,sizeof(c)) && !strcmp(c,"VOLT 0.000"));
    chk("NaN отвергнут", !psuBuildSetVolt(NAN,c,sizeof(c)));
    chk("inf отвергнут", !psuBuildSetCurr(INFINITY,c,sizeof(c)));
    chk("ток 1.5 A", psuBuildSetCurr(1.5f,c,sizeof(c)) && !strcmp(c,"CURR 1.500"));
    printf("       ('VOLT nan' прибор истолковал бы непредсказуемо)\n");
  }

  printf("\n6) Сверка с INA226 (P-05)\n");
  {
    chk("совпадение -> тревоги нет", !psuDiscrepancyAlarm(psuCurrentDiscrepancyPct(1.000f,1.002f)));
    float d=psuCurrentDiscrepancyPct(1.000f,1.100f);
    chk("расхождение 10% -> тревога", psuDiscrepancyAlarm(d));
    printf("       расхождение %.1f%%\n",d);
    chk("малый ток -> сверка невозможна", std::isnan(psuCurrentDiscrepancyPct(0.001f,0.5f)));
    chk("нет данных INA -> NAN", std::isnan(psuCurrentDiscrepancyPct(1.0f,NAN)));
  }

  printf("\n7) Опрос одним запросом вместо четырёх\n");
  {
    chk("первый шаг — MEAS:ALL:INFO?", !strcmp(psuPollStep(0),"MEAS:ALL:INFO?"));
    chk("кольцевой обход", !strcmp(psuPollStep(PSU_POLL_COUNT),"MEAS:ALL:INFO?"));
    chk("вопрос требует ответа", psuExpectsResponse("VOLT?"));
    chk("уставка ответа не ждёт", !psuExpectsResponse("VOLT 5.0"));
  }

  printf("\n8) Исполнитель: аварийный стоп проходит всегда\n");
  {
    cxReset();
    CxDecision d;
    const char* body="{\"ok\":true,\"cmd\":{\"id\":1,\"op\":\"estop_psu\",\"value\":0}}";
    chk("команда найдена", cxHandleAck(body,true,false,false,d));
    chk("исполняется при идущем опыте", d.execute);
    chk("действие — снять напряжение", d.action==CXA_PSU_ESTOP);
    printf("       (pumpsLocked=true, outputAllowed=false — всё равно проходит)\n");
  }

  printf("\n9) Второй рубеж: deadman блокирует включение выхода\n");
  {
    cxReset();
    CxDecision d;
    const char* body="{\"cmd\":{\"id\":2,\"op\":\"psu_output_on\"}}";
    cxHandleAck(body,false,false,false,d);
    chk("включение отклонено", !d.execute);
    chk("причина названа", !strcmp(cxAckErr,"output locked by deadman"));
    printf("       (главный мог не знать о срабатывании защиты)\n");
    cxReset();
    cxHandleAck(body,false,true,false,d);
    chk("при разрешении — исполняется", d.execute && d.action==CXA_PSU_OUTPUT && d.arg1==1);
  }

  printf("\n10) Защита от повторного исполнения\n");
  {
    cxReset();
    CxDecision d;
    const char* body="{\"cmd\":{\"id\":5,\"op\":\"pump_test\",\"pump\":1,\"sec\":5}}";
    cxHandleAck(body,false,true,true,d);
    chk("первый раз исполняется", d.execute && d.action==CXA_PUMP_TEST);
    cxAckId=0;                                  // имитация потери ack
    cxHandleAck(body,false,true,true,d);
    chk("ПОВТОРНО НЕ исполняется", !d.execute);
    chk("помечено как dup", cxAckDup && cxAckOk);
    printf("       (без этого насос запустился бы второй раз)\n");
  }

  printf("\n11) Гонка: стоп между потерянным ack и повтором\n");
  {
    cxReset();
    CxDecision d;
    cxHandleAck("{\"cmd\":{\"id\":1,\"op\":\"pump_test\",\"pump\":0,\"sec\":5}}",false,true,true,d);
    chk("пуск исполнен", d.execute);
    cxAckId=0;
    cxHandleAck("{\"cmd\":{\"id\":2,\"op\":\"pump_stop_all\"}}",false,true,true,d);
    chk("стоп исполнен", d.execute && d.action==CXA_PUMP_STOP_ALL);
    cxAckId=0;
    cxHandleAck("{\"cmd\":{\"id\":1,\"op\":\"pump_test\",\"pump\":0,\"sec\":5}}",false,true,true,d);
    chk("повтор пуска ПОСЛЕ стопа отклонён", !d.execute);
    printf("       (кольцо из 8 id, а не одно число — дефект Build 5)\n");
  }

  printf("\n12) Разбор берёт поля из объекта cmd\n");
  {
    cxReset();
    CxDecision d;
    // id верхнего уровня не должен увести парсер
    const char* tricky="{\"ok\":true,\"id\":777,\"value\":99,"
                       "\"cmd\":{\"id\":3,\"op\":\"psu_set_v\",\"value\":12.5}}";
    cxHandleAck(tricky,false,true,true,d);
    chk("исполнена id=3, не 777", d.id==3);
    chk("уставка 12.5, не 99", near_(d.fval,12.5f));
    chk("обрезанный пакет отвергнут",
        !cxHandleAck("{\"cmd\":{\"id\":9,\"op\":\"estop",false,true,true,d));
  }

  printf("\n13) Отказ можно повторить, успех — нет\n");
  {
    cxReset();
    CxDecision d;
    const char* body="{\"cmd\":{\"id\":7,\"op\":\"pump_test\",\"pump\":0,\"sec\":5}}";
    cxHandleAck(body,true,true,true,d);          // опыт идёт
    chk("отказ по блокировке", !d.execute && !strcmp(cxAckErr,"pumps locked"));
    cxAckId=0;
    cxHandleAck(body,false,true,true,d);         // опыт закончился
    chk("повтор после снятия блокировки СРАБОТАЛ", d.execute);
    chk("это не dup", !cxAckDup);
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
