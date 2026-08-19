// [build6.00] Карта каналов и мультиплексор: проверка ДО монтажа.
// Ошибка в монтажной таблице проявилась бы как «два датчика показывают
// одно и то же» — найти это на стенде дорого, поэтому проверяем здесь.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <string>
using String = std::string;
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}

#include "../../firmware/node/i2c_mux.h"

int main(){
  printf("=== BUILD6 КАРТА КАНАЛОВ И МУЛЬТИПЛЕКСОР ===\n\n");

  printf("1) Потребность закрыта: 13 каналов\n");
  {
    chk("в карте 13 каналов", CHAN_COUNT==13);
    uint8_t ph=0,ise=0,orp=0,ec=0,w=0;
    for(uint8_t i=0;i<CHAN_COUNT;i++){
      switch(CHAN_MAP[i].kind){
        case CH_PH: ph++; break;   case CH_ISE: ise++; break;
        case CH_ORP: orp++; break; case CH_EC: ec++; break;
        case CH_WEIGHT: w++; break;
      }
    }
    printf("       pH=%u ИСЭ=%u ОВП=%u EC=%u вес=%u\n",ph,ise,orp,ec,w);
    chk("pH 4 шт (2 входа + 2 выхода)", ph==4);
    chk("ИСЭ 4 шт", ise==4);
    chk("ОВП 2 шт", orp==2);
    chk("EC 2 шт", ec==2);
    chk("вес 1", w==1);
  }

  printf("\n2) БЕЗ мультиплексора 13 каналов НЕ ПОМЕЩАЮТСЯ\n");
  {
    // 4 адреса x 2 дифф. пары = 8 каналов на одной шине
    chk("физический предел одной шины = 8", 4*2==8);
    chk("нужно больше предела", CHAN_COUNT>8);
    printf("       нужно %u, помещается 8 -> мультиплексор обязателен\n",CHAN_COUNT);
  }

  printf("\n3) Карта корректна: нет двух каналов на одном входе\n");
  {
    uint8_t dup=0xFF;
    bool ok=chanMapValid(&dup);
    chk("дубликатов нет", ok);
    if(!ok) printf("       дубликат: %s\n",CHAN_MAP[dup].key);
    printf("       (иначе два датчика молча показывали бы одно значение)\n");
  }

  printf("\n4) Сегмент = точка отбора (метрологическое требование)\n");
  {
    // Все каналы одной точки обязаны быть в ОДНОМ сегменте
    struct { const char* a; const char* b; const char* why; } pairs[] = {
      {"ph_anode_in","ise_anode_in",  "pH и Na+ входа анолита"},
      {"ph_anode_out","ise_anode_out","pH и Na+ выхода анолита"},
      {"ph_cath_in","ise_cath_in",    "pH и Na+ входа католита"},
      {"ph_cath_out","ise_cath_out",  "pH и Na+ выхода католита"},
      {"ph_cath_out","orp_cath",      "pH и ОВП католита"},
    };
    bool all=true;
    for(auto&p:pairs){
      uint8_t i=chanIndexOf(p.a), j=chanIndexOf(p.b);
      bool same = (i<CHAN_COUNT && j<CHAN_COUNT && CHAN_MAP[i].seg==CHAN_MAP[j].seg);
      if(!same){ all=false; printf("       РАЗНЕСЕНЫ: %s\n",p.why); }
    }
    chk("электроды одной точки в одном сегменте", all);
    printf("       нужно для поправки Никольского-Эйзенмана:\n");
    printf("       pH и [Na+] должны быть измерены ОДНОВРЕМЕННО\n");
  }

  printf("\n5) Целевой продукт NaOH измеряется\n");
  {
    uint8_t i=chanIndexOf("ph_cath_out");
    chk("канал pH выхода католита есть", i<CHAN_COUNT);
    chk("ИСЭ там же", chanIndexOf("ise_cath_out")<CHAN_COUNT);
    chk("в том же сегменте", CHAN_MAP[i].seg==CHAN_MAP[chanIndexOf("ise_cath_out")].seg);
    printf("       (щелочная ошибка pH-электрода до -1.71 pH при pH 13,\n");
    printf("        поправка требует одновременного [Na+])\n");
  }

  printf("\n6) Занятость мультиплексора и запас\n");
  {
    uint8_t used=chanSegmentsUsed();
    printf("       занято сегментов: %u из %u\n",used,MUX_SEG_COUNT);
    chk("влезает в 8 сегментов", used<=MUX_SEG_COUNT);
    chk("есть запас на расширение", used<MUX_SEG_COUNT);
    printf("       свободно %u сегментов = до %u доп. каналов\n",
          MUX_SEG_COUNT-used,(MUX_SEG_COUNT-used)*4*2);
  }

  printf("\n7) Маска выбора сегмента\n");
  {
    chk("сегмент 0 -> 0x01", muxSegMask(0)==0x01);
    chk("сегмент 3 -> 0x08", muxSegMask(3)==0x08);
    chk("сегмент 7 -> 0x80", muxSegMask(7)==0x80);
    chk("недопустимый -> 0 (все выключены)", muxSegMask(8)==0);
    chk("MUX_SEG_NONE -> 0", muxSegMask(MUX_SEG_NONE)==0);
  }

  printf("\n8) Время цикла: 13 каналов должны уложиться в 1 Гц\n");
  {
    uint32_t t128=chanCycleTimeMs(128,1);
    uint32_t t128x8=chanCycleTimeMs(128,8);
    uint32_t t8=chanCycleTimeMs(8,1);
    printf("       128 SPS, 1 выборка:  %4u мс\n",t128);
    printf("       128 SPS, 8 выборок:  %4u мс\n",t128x8);
    printf("         8 SPS, 1 выборка:  %4u мс\n",t8);
    chk("128 SPS укладывается в 1000 мс", t128<1000);
    chk("с усреднением 8 тоже укладывается", t128x8<1000);
    chk("8 SPS НЕ укладывается -> усреднять программно", t8>1000);
    printf("       вывод: 128 SPS + усреднение вместо аппаратных 8 SPS\n");
  }

  printf("\n9) Поиск канала по имени\n");
  {
    chk("существующий найден", chanIndexOf("ec_cath")<CHAN_COUNT);
    chk("несуществующий -> CHAN_COUNT", chanIndexOf("нет_такого")==CHAN_COUNT);
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
