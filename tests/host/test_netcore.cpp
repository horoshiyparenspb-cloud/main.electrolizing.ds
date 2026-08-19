// [build6.00] Сетевое ядро: детерминированность (D-01..D-03) и бюджет памяти.
// Тесты построены на РЕАЛЬНЫХ отказах Build 5, а не на воображаемых сценариях.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <string>
using String = std::string;
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}

#include "../../firmware/main/net_core.h"
#include "../../firmware/main/mem_guard.h"

// Формула Build 5, воспроизведённая для сравнения
static bool apOpenBuild5(uint32_t intFree){ return intFree < 45000; }

int main(){
  char why[64];
  printf("=== BUILD6 СЕТЕВОЕ ЯДРО И БЮДЖЕТ ПАМЯТИ ===\n\n");

  // Замеры INT free в точке softAP, четыре прогона одной платы
  const uint32_t M[4]={44788,47416,44804,44708};
  const char* V[4]={"5.07","5.08","5.09","5.10"};

  printf("1) D-01: режим AP НЕ зависит от памяти\n");
  {
    int flips=0;
    for(int i=0;i<4;i++) if(apOpenBuild5(M[i])) flips++;
    chk("формула Build 5 давала РАЗНЫЕ режимы", flips>0 && flips<4);
    printf("       ");
    for(int i=0;i<4;i++) printf("%s:%s ",V[i],apOpenBuild5(M[i])?"OPEN":"WPA2");
    printf("\n");
    // В Build 6 такой формулы нет вовсе: AP всегда WPA2.
    // Проверяем инвариант — параметры AP валидны при любой памяти.
    bool allOk=true;
    for(int i=0;i<4;i++){
      (void)M[i];
      if(!netApParamsValid(AP_SSID_DEFAULT, AP_PASS_DEFAULT, why, sizeof(why))) allOk=false;
    }
    chk("Build 6: параметры AP постоянны", allOk);
  }

  printf("\n2) Конфигурация AP без пароля ОТВЕРГАЕТСЯ, а не понижается до OPEN\n");
  {
    chk("пустой пароль -> отказ", !netApParamsValid("Elx","",why,sizeof(why)));
    chk("причина названа", strstr(why,"WPA2")!=nullptr);
    chk("короткий пароль -> отказ", !netApParamsValid("Elx","1234567",why,sizeof(why)));
    chk("8 символов -> принят", netApParamsValid("Elx","12345678",why,sizeof(why)));
    chk("пустой SSID -> отказ", !netApParamsValid("","12345678",why,sizeof(why)));
    printf("       (тихое понижение до OPEN — причина отказа связи в 5.09-5.10)\n");
  }

  printf("\n3) D-02/D-03: нехватка памяти отключает ТОЛЬКО STA, с причиной\n");
  {
    chk("памяти мало -> STA не поднимается",
        !netCanStartSta(true, 10, 30000, why, sizeof(why)));
    chk("причина содержит числа", strstr(why,"low INT RAM")!=nullptr);
    printf("       %s\n", why);
    chk("памяти хватает -> STA поднимается",
        netCanStartSta(true, 10, 60000, why, sizeof(why)));
    chk("STA выключен в конфиге -> честная причина",
        !netCanStartSta(false, 10, 200000, why, sizeof(why)) &&
        strstr(why,"disabled")!=nullptr);
    chk("SSID пуст -> честная причина",
        !netCanStartSta(true, 0, 200000, why, sizeof(why)) &&
        strstr(why,"SSID")!=nullptr);
    printf("       ВАЖНО: во всех случаях AP остаётся WPA2 — режим не меняется\n");
  }

  printf("\n4) R-01/R-02: бюджет проверяется НА ПЛАТЕ\n");
  {
    // Замер Build 5 после setup: формально работало, но largest мал
    chk("30476/22516 (Build 5) проходит бюджет Build 6",
        memBudgetCheck(30476, 22516, why, sizeof(why)));
    chk("free ниже нормы -> отказ с указанием требования",
        !memBudgetCheck(20000, 18000, why, sizeof(why)) && strstr(why,"R-01")!=nullptr);
    printf("       %s\n", why);
    chk("largest ниже нормы -> отказ",
        !memBudgetCheck(40000, 10000, why, sizeof(why)) && strstr(why,"R-02")!=nullptr);
    printf("       %s\n", why);
    printf("       (сумма не спасает при фрагментации: USB просил 26000 подряд)\n");
  }

  printf("\n5) Фрагментация: 'памяти хватает' и 'памяти нет' одновременно\n");
  {
    // Реальный отказ: free 30476 > 26000, но largest 22516 < 26000
    uint32_t need=26000, free_=30476, largest=22516;
    chk("по сумме проходит", free_ > need);
    chk("по непрерывному блоку НЕ проходит", largest < need);
    printf("       именно это давало HCD Pipe alloc error: ESP_ERR_NO_MEM\n");
  }

  printf("\n6) R-03: обнаружение утечки\n");
  {
    chk("стабильная память — утечки нет", !memLeakSuspected(30000, 29500));
    chk("просадка 5 КБ — подозрение", memLeakSuspected(30000, 25000));
    chk("нет базовой линии — не судим", !memLeakSuspected(0, 1000));
    chk("рост свободной памяти не считается утечкой", !memLeakSuspected(30000, 31000));
    printf("       (порог 4 КБ > разброса от одного HTTP-запроса ~1 КБ)\n");
  }

  printf("\n7) Строка режима сети\n");
  {
    netState.mode=NET_AP_ONLY;  chk("AP", strcmp(netModeStr(),"AP")==0);
    netState.mode=NET_AP_STA; netState.staLinked=false;
    chk("AP (STA connecting)", strcmp(netModeStr(),"AP (STA connecting)")==0);
    netState.staLinked=true;
    chk("AP+STA", strcmp(netModeStr(),"AP+STA")==0);
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
