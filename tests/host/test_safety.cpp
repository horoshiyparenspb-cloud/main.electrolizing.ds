// [build6.00] Блокировки после ревизии: три состояния датчика и явный
// гистерезис. Проверяются дефекты Build 5, ради которых модуль переписан.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}

#include "../../firmware/main/process_safety.h"

static uint32_t T0=100000;

int main(){
  char why[64];
  printf("=== BUILD6 БЛОКИРОВКИ (после ревизии) ===\n\n");

  printf("1) ГЛАВНОЕ: три состояния датчика вместо двух\n");
  {
    chk("смонтирован, данные в норме", safetyJudge(true,false,50.0f,5.0f)==SV_OK);
    chk("смонтирован, значение мало",  safetyJudge(true,false,1.0f,5.0f)==SV_LOW);
    chk("смонтирован, данных НЕТ -> отказ канала",
        safetyJudge(true,false,NAN,5.0f)==SV_FAILED);
    chk("не смонтирован, без разрешения -> блок",
        safetyJudge(false,false,NAN,5.0f)==SV_ABSENT_BLOCK);
    chk("не смонтирован, разрешено -> работаем",
        safetyJudge(false,true,NAN,5.0f)==SV_ABSENT_OK);
    printf("       (Build 5 знал только 'есть данные'/'нет данных':\n");
    printf("        отсутствие расходомера = вечный TRIP, стенд не запустить)\n");
  }

  printf("\n2) Поэтапное оснащение: работа без расходомера\n");
  {
    safetyReset(); equip.hasTemp=true; equip.hasFlow=false;
    safetyResetOnStart(T0);
    uint32_t t=T0+safety.startupGraceMs+1000;
    chk("без разрешения — опыт остановлен",
        safetyCheckDuringRun(true,100,NAN,30.0f,t));
    chk("причина названа", !strcmp(safetyState.reason,"no flow sensor"));
    equip.allowNoFlow=true;
    chk("с разрешения — работаем", !safetyCheckDuringRun(true,100,NAN,30.0f,t));
    chk("но уровень WARN, не OK", safetyState.level==SAFE_WARN);
    chk("предупреждение о снижении защиты",
        !strcmp(safetyState.reason,"reduced protection"));
    printf("       (оператор постоянно видит, что идёт без датчика)\n");
  }

  printf("\n3) Отказ смонтированного датчика — авария\n");
  {
    safetyReset(); equip.hasFlow=true; equip.hasTemp=true;
    safetyResetOnStart(T0);
    uint32_t t=T0+safety.startupGraceMs+safety.flowConfirmMs+1000;
    safetyCheckDuringRun(true,100,NAN,30.0f,T0+safety.startupGraceMs+100);
    chk("смонтирован но молчит -> TRIP",
        safetyCheckDuringRun(true,100,NAN,30.0f,t));
    chk("причина 'flow channel failed'",
        !strcmp(safetyState.reason,"flow channel failed"));
    printf("       (отличается от 'датчика нет' — разные неисправности)\n");
  }

  printf("\n4) ИСПРАВЛЕН гистерезис температуры\n");
  {
    // Build 5: 55 - 55*0.15*0.1 = 54.175 -> возврат через 0.83 C
    float b5 = 55.0f - 55.0f*0.15f*0.1f;
    float b6 = safety.tempTripC - safety.tempHystC;
    printf("       Build 5: возврат при %.2f C (через %.2f C)\n",b5,55.0f-b5);
    printf("       Build 6: возврат при %.2f C (через %.2f C)\n",b6,55.0f-b6);
    chk("гистерезис Build 6 шире", (55.0f-b6) > (55.0f-b5));
    chk("задан в градусах, а не долей", safety.tempHystC>=1.0f);
    printf("       (коэффициент 0.1 в Build 5 ничем не обоснован)\n");
  }

  printf("\n5) Подтверждение по времени: одиночный сбой не роняет опыт\n");
  {
    safetyReset(); equip.hasFlow=true; equip.hasTemp=true;
    safetyResetOnStart(T0);
    uint32_t t=T0+safety.startupGraceMs+100;
    chk("расход упал — сразу НЕ останавливаем",
        !safetyCheckDuringRun(true,100,1.0f,30.0f,t));
    chk("через 2 с всё ещё терпим",
        !safetyCheckDuringRun(true,100,1.0f,30.0f,t+2000));
    chk("через 5 с — останов",
        safetyCheckDuringRun(true,100,1.0f,30.0f,t+safety.flowConfirmMs+100));
    printf("       (наивное 'if flow<MIN stop()' убило бы часовой опыт\n");
    printf("        на первом потерянном кадре)\n");
  }

  printf("\n6) Пусковая задержка: перистальтика выходит на режим\n");
  {
    safetyReset(); equip.hasFlow=true; equip.hasTemp=true;
    safetyResetOnStart(T0);
    chk("нулевой расход в первые секунды — норма",
        !safetyCheckDuringRun(true,100,0.0f,25.0f,T0+1000));
    chk("и через 15 с ещё норма",
        !safetyCheckDuringRun(true,100,0.0f,25.0f,T0+15000));
  }

  printf("\n7) Тепловой разгон ловится раньше уставки\n");
  {
    safetyReset(); equip.hasFlow=true; equip.hasTemp=true;
    safetyResetOnStart(T0);
    uint32_t t=T0+safety.startupGraceMs+1000;
    // нагрев 20 C/мин при температуре всего 38 C
    float temp=30.0f;
    bool tripped=false;
    for(int i=0;i<8 && !tripped;i++){
      temp += 20.0f/60.0f*3.0f;                 // 3 с шаг
      t += 3000;
      tripped = safetyCheckDuringRun(true,100,50.0f,temp,t);
    }
    chk("разгон обнаружен", tripped);
    printf("       сработал при T=%.1f C (уставка %.1f C)\n",temp,safety.tempTripC);
    chk("раньше уставки по уровню", temp < safety.tempTripC);
    chk("причина 'temp runaway'", !strcmp(safetyState.reason,"temp runaway"));
  }

  printf("\n8) Потеря узла = слепой режим\n");
  {
    safetyReset(); equip.hasFlow=true; equip.hasTemp=true;
    safetyResetOnStart(T0);
    uint32_t t=T0+safety.startupGraceMs+1000;
    chk("узел offline -> TRIP", safetyCheckDuringRun(false,100,50.0f,30.0f,t));
    safetyResetOnStart(T0);
    chk("узел молчит дольше порога -> TRIP",
        safetyCheckDuringRun(true,safety.nodeLostMs+1000,50.0f,30.0f,t));
    printf("       (иначе опыт шёл бы вслепую: цели по pH молча пропускались)\n");
  }

  printf("\n9) Гейт пуска\n");
  {
    safetyReset();
    chk("узел offline -> пуск запрещён", !safetyCanStart(false,50,25,why,sizeof(why)));
    equip.hasTemp=false; equip.hasFlow=true;
    chk("нет термометра -> запрещён", !safetyCanStart(true,50,NAN,why,sizeof(why)));
    printf("       причина: %s\n",why);
    equip.hasTemp=true;
    chk("уже горячо -> запрещён", !safetyCanStart(true,50,50.0f,why,sizeof(why)));
    chk("всё в норме -> разрешён", safetyCanStart(true,50,25.0f,why,sizeof(why)));
    chk("нулевой расход до пуска насосов не мешает",
        safetyCanStart(true,0.0f,25.0f,why,sizeof(why)));
  }

  printf("\n10) Предупреждения не глушат аварию\n");
  {
    safetyReset(); equip.hasFlow=true; equip.hasTemp=true;
    safetyResetOnStart(T0);
    uint32_t t=T0+safety.startupGraceMs+1000;
    safetyCheckDuringRun(true,100,8.0f,30.0f,t);
    chk("низкий расход -> WARN", safetyState.level==SAFE_WARN);
    chk("опыт продолжается", safetyState.level!=SAFE_TRIP);
    // а теперь перегрев
    safetyCheckDuringRun(true,100,50.0f,60.0f,t);
    bool trip=safetyCheckDuringRun(true,100,50.0f,60.0f,t+safety.tempConfirmMs+100);
    chk("перегрев -> TRIP", trip);
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
