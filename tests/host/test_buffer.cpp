// [build6.00] Буфер телеметрии и защита от потери данных (вариант B).
// Проверяется не «код работает», а что данные НЕ ТЕРЯЮТСЯ молча и что
// отсутствие датчика невозможно спутать с нулевым показанием.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <string>
using String = std::string;
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}

#include "../../firmware/node/telemetry_buffer.h"
#include "../../firmware/node/i2c_mux.h"

static TelemetryRec ringMem[64];
static void useStaticRing(uint32_t cap){
  tbRing=ringMem; tbCapacity=cap; tbHead=tbTail=tbCount=0; tbDropped=tbSent=0;
}

int main(){
  printf("=== BUILD6 БУФЕРИЗАЦИЯ И ПОЭТАПНОЕ ОСНАЩЕНИЕ ===\n\n");

  printf("1) Размер записи и автономия\n");
  {
    printf("       запись = %u Б (бинарно)\n",(unsigned)sizeof(TelemetryRec));
    chk("запись компактна (<160 Б)", sizeof(TelemetryRec)<160);
    uint32_t c2=tbCapacityFor(2u*1024*1024);
    printf("       2 МБ PSRAM = %u записей = %.1f ч при 1 Гц\n",c2,tbHoursFor(c2,1000));
    chk("2 МБ дают >4 ч автономии", tbHoursFor(c2,1000)>4.0f);
    // JSON того же содержания ~700 Б
    chk("бинарный формат выигрывает у JSON в разы", 700/sizeof(TelemetryRec)>=4);
  }

  printf("\n2) ГЛАВНОЕ: нет данных != ноль\n");
  {
    TelemetryRec r; tbRecInit(r,1000);
    bool allNan=true;
    for(uint8_t i=0;i<TB_CHAN_MAX;i++) if(!std::isnan(r.chan[i])) allNan=false;
    chk("все каналы инициализированы NAN", allNan);
    chk("температуры NAN", std::isnan(r.temp[0]));
    chk("расход NAN", std::isnan(r.flowA));
    chk("БП NAN", std::isnan(r.psuV));
    printf("       (pH=0 — правдоподобное значение, оператор бы поверил)\n");
  }

  printf("\n3) Кольцо: при переполнении теряются СТАРЫЕ, и это видно\n");
  {
    useStaticRing(8);
    for(int i=0;i<8;i++){ TelemetryRec r; tbRecInit(r,(uint32_t)(1000+i)); tbPush(r); }
    chk("буфер заполнен", tbCount==8);
    chk("потерь пока нет", tbDropped==0);
    TelemetryRec r; tbRecInit(r,9999); tbPush(r);
    chk("переполнение зафиксировано", tbDropped==1);
    chk("глубина не выросла", tbCount==8);
    TelemetryRec out;
    chk("самая старая вытеснена", tbPeek(out) && out.ts==1001);
    printf("       (свежие данные важнее старых, но потеря НЕ молчаливая)\n");
  }

  printf("\n4) Целостность: битая запись не выдаётся за настоящую\n");
  {
    useStaticRing(8);
    TelemetryRec r; tbRecInit(r,5000); r.chan[0]=7.35f; tbPush(r);
    TelemetryRec out;
    chk("нормальная запись читается", tbPeek(out) && out.chan[0]>7.3f);
    chk("CRC совпадает", tbRecIntact(out));
    ringMem[0].chan[0]=99.9f;              // порча в памяти
    chk("порча обнаружена", !tbRecIntact(ringMem[0]));
    chk("битая запись отброшена при чтении", !tbPeek(out));
    chk("и удалена из очереди", tbCount==0);
  }

  printf("\n5) Досыл: подтверждение освобождает место\n");
  {
    useStaticRing(8);
    for(int i=0;i<3;i++){ TelemetryRec r; tbRecInit(r,(uint32_t)(2000+i)); tbPush(r); }
    TelemetryRec out;
    tbPeek(out); chk("первая = самая старая", out.ts==2000);
    tbAck();     chk("после ack осталось 2", tbCount==2);
    tbPeek(out); chk("следующая по порядку", out.ts==2001);
    chk("счётчик отправленных растёт", tbSent==1);
    chk("заполненность считается", tbFillPercent()==25);
  }

  printf("\n6) РАЗДЕЛЕНИЕ ПО ЯДРАМ: буфер не спасёт от зависания USB\n");
  {
    const char* why=nullptr;
    chk("раскладка задач корректна", taskLayoutValid(&why));
    // измерения обязаны быть отдельно от блокирующих задач
    uint8_t measCore=99, usbCore=99;
    for(uint8_t i=0;i<TASK_COUNT;i++){
      if(!strcmp(TASK_LAYOUT[i].name,"meas"))    measCore=TASK_LAYOUT[i].core;
      if(!strcmp(TASK_LAYOUT[i].name,"psu_usb")) usbCore =TASK_LAYOUT[i].core;
    }
    printf("       meas -> ядро %u | psu_usb -> ядро %u\n",measCore,usbCore);
    chk("измерения и USB на РАЗНЫХ ядрах", measCore!=usbCore);
    printf("       (иначе блокирующий USB-вызов остановит опрос датчиков,\n");
    printf("        и в буфер нечего будет класть — буфер тут бессилен)\n");
  }

  printf("\n7) Поэтапное оснащение: состав определяется сканированием\n");
  {
    for(uint8_t i=0;i<CHAN_COUNT;i++) chanPresent[i]=false;
    chk("ничего не смонтировано -> маска 0", chanMountedMask()==0);
    uint8_t iPh=chanIndexOf("ph_cath_out");
    chanPresent[iPh]=true;
    chk("после установки датчика бит выставлен", chanMountedMask()!=0);
    uint16_t add=0,rem=0;
    chk("изменение состава обнаружено", chanMaskChanged(0,chanMountedMask(),&add,&rem));
    chk("канал помечен как добавленный", add!=0 && rem==0);
    chanPresent[iPh]=false;
    chanMaskChanged(1u<<iPh,chanMountedMask(),&add,&rem);
    chk("снятие датчика тоже видно", rem!=0);
    printf("       (событие идёт в фискальный журнал: иначе в архиве\n");
    printf("        необъяснимо, почему величина появилась или исчезла)\n");
  }

  printf("\n8) Минимальный состав для пуска опыта\n");
  {
    for(uint8_t i=0;i<CHAN_COUNT;i++) chanPresent[i]=false;
    const char* why=nullptr;
    chk("пустой стенд -> пуск запрещён", !chanMinimalSetOk(chanMountedMask(),&why));
    printf("       причина: %s\n",why);
    chanPresent[chanIndexOf("ph_cath_out")]=true;
    chk("с pH выхода католита -> пуск разрешён", chanMinimalSetOk(chanMountedMask(),&why));
    printf("       (остальные каналы желательны, но не блокируют оснащение)\n");
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
