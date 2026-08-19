// [build6.00] Калибровка после ревизии: адресация по имени и исправленная
// температурная компенсация pH. Проверяются именно те дефекты Build 5,
// ради которых модуль переписан.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}
static bool near_(float a,float b,float e){return fabsf(a-b)<e;}

#include "../../firmware/main/calibration.h"

static float nernstS(float Tc){ return 0.19841e-3f*(273.15f+Tc); }   // В/pH

int main(){
  printf("=== BUILD6 КАЛИБРОВКА (после ревизии) ===\n\n");

  printf("1) ГЛАВНОЕ: канал адресуется ИМЕНЕМ, а не индексом\n");
  {
    calReset();
    uint8_t a=calRegister("ph_cath_out",SK_PH,CAL_LINEAR);
    uint8_t b=calRegister("orp_cath",   SK_ORP,CAL_LINEAR);
    chk("оба зарегистрированы", a==0 && b==1);
    // вставляем канал В СЕРЕДИНУ списка — в Build 5 это сдвинуло бы индексы
    uint8_t c=calRegister("ph_anode_in",SK_PH,CAL_LINEAR);
    chk("новый канал добавлен", c==2);
    chk("поиск по имени устойчив", calIndexOf("orp_cath")==1);
    chk("повторная регистрация не дублирует", calRegister("orp_cath",SK_ORP,CAL_LINEAR)==1);
    printf("       (в Build 5 вставка в enum сдвинула бы индексы:\n");
    printf("        калибровка pH молча применилась бы к ОВП)\n");
  }

  printf("\n2) Повторная регистрация НЕ стирает калибровку\n");
  {
    calReset();
    calRegister("ph_cath_out",SK_PH,CAL_LINEAR);
    float S=nernstS(25.0f);
    calTwoPoint("ph_cath_out",(7-4.01f)*S,4.01f,(7-6.86f)*S,6.86f,25.0f);
    chk("откалиброван", calTable[0].valid==1);
    calRegister("ph_cath_out",SK_PH,CAL_LINEAR);      // датчик вернули с поверки
    chk("калибровка сохранена", calTable[0].valid==1);
    printf("       (датчик мог сниматься на поверку и возвращаться)\n");
  }

  printf("\n3) ИСПРАВЛЕНО: температурная компенсация вокруг изопотенциальной точки\n");
  {
    // Электрод со смещением 50 мВ (изношенный)
    const float Viso=0.050f, Tcal=25.0f, T=60.0f;
    calReset();
    calRegister("ph",SK_PH,CAL_LINEAR);
    float E1=Viso+(7-4.01f)*nernstS(Tcal);
    float E2=Viso+(7-6.86f)*nernstS(Tcal);
    chk("калибровка по буферам", calTwoPoint("ph",E1,4.01f,E2,6.86f,Tcal));
    chk("изопотенциальная точка найдена", near_(calTable[0].isoV,Viso,1e-4f));
    printf("       isoV = %.1f мВ (заложено %.0f мВ)\n",calTable[0].isoV*1000,Viso*1000);

    // Проба pH 13 при 60 C
    float E=Viso+(7-13.0f)*nernstS(T);
    float got=calApply("ph",E,T);
    printf("       pH 13 при 60 C -> получено %.4f (ошибка %+.4f)\n",got,got-13.0f);
    chk("ошибка < 0.01 pH", fabsf(got-13.0f)<0.01f);
    printf("       (формула Build 5 давала +0.089 pH при этом смещении)\n");
  }

  printf("\n4) Без смещения обе формулы совпадают\n");
  {
    calReset(); calRegister("ph",SK_PH,CAL_LINEAR);
    float S=nernstS(25.0f);
    calTwoPoint("ph",(7-4.01f)*S,4.01f,(7-6.86f)*S,6.86f,25.0f);
    chk("isoV ~ 0", fabsf(calTable[0].isoV)<1e-4f);
    float E=(7-13.0f)*nernstS(60.0f);
    chk("pH 13 воспроизводится", near_(calApply("ph",E,60.0f),13.0f,0.01f));
    printf("       (дефект проявлялся только на электродах со смещением)\n");
  }

  printf("\n5) Тип датчика задан ЯВНО, не выводится из индекса\n");
  {
    calReset();
    calRegister("weight",SK_WEIGHT,CAL_LINEAR);   // униполярный ПЕРВЫМ
    calRegister("ph",    SK_PH,    CAL_LINEAR);   // биполярный вторым
    calTwoPoint("weight",0.0f,0.0f,1.0f,1000.0f,25.0f);
    calTwoPoint("ph",0.1f,4.0f,-0.1f,10.0f,25.0f);
    chk("вес при 0 В — валиден", isfinite(calApply("weight",0.0f,25.0f)));
    chk("pH при 0 В — клиппинг", std::isnan(calApply("ph",0.0f,25.0f)));
    printf("       (в Build 5 условие 'ch <= CAL_NA_C' зависело от порядка)\n");
  }

  printf("\n6) Клиппинг: проверяется МОДУЛЬ, а не знак\n");
  {
    calReset(); calRegister("ph",SK_PH,CAL_LINEAR);
    calTwoPoint("ph",0.1f,4.0f,-0.1f,10.0f,25.0f);
    chk("ровно ноль -> клиппинг", std::isnan(calApply("ph",0.0f,25.0f)));
    chk("+0.2 мВ -> клиппинг",    std::isnan(calApply("ph",0.0002f,25.0f)));
    chk("-0.2 мВ -> клиппинг",    std::isnan(calApply("ph",-0.0002f,25.0f)));
    chk("-100 мВ -> ВАЛИДНО",     isfinite(calApply("ph",-0.1f,25.0f)));
    printf("       (щелочной католит даёт отрицательную ЭДС — она легитимна)\n");
    chk("счётчик клиппинга растёт", calStats.clipCount[0]>0);
  }

  printf("\n7) Неоткалиброванный канал — NAN, не ноль\n");
  {
    calReset(); calRegister("orp",SK_ORP,CAL_LINEAR);
    chk("без калибровки -> NAN", std::isnan(calApply("orp",0.5f,25.0f)));
    chk("несуществующий канал -> NAN", std::isnan(calApply("нет_такого",0.5f,25.0f)));
    printf("       (ноль оператор принял бы за измерение)\n");
  }

  printf("\n8) ИСЭ по Нернсту\n");
  {
    calReset(); calRegister("ise",SK_ISE,CAL_NERNST);
    chk("калибровка 1.0 M / 0.1 M", calTwoPoint("ise",0.200f,1.0f,0.14084f,0.1f,25.0f));
    float c=calApply("ise",0.200f,25.0f);
    chk("1.0 M воспроизводится", near_(c,1.0f,0.02f));
    printf("       наклон %.1f мВ/декаду (теория 59.16)\n",calTable[0].slope*1000);
    chk("наклон близок к теоретическому", near_(calTable[0].slope*1000,59.16f,2.0f));
    chk("отрицательная концентрация невозможна", !calTwoPoint("ise",0.2f,-1.0f,0.1f,0.1f,25.0f));
  }

  printf("\n9) Достоверность pH-электрода\n");
  {
    calReset(); calRegister("ph",SK_PH,CAL_LINEAR);
    float S=nernstS(25.0f);
    calTwoPoint("ph",(7-4.01f)*S,4.01f,(7-6.86f)*S,6.86f,25.0f);
    float pct=calPhSlopePct(0);
    printf("       наклон %.1f %% от теоретического\n",pct);
    chk("исправный электрод ~100 %", near_(pct,100.0f,2.0f));
    // изношенный: наклон 80 %
    calReset(); calRegister("ph",SK_PH,CAL_LINEAR);
    calTwoPoint("ph",(7-4.01f)*S*0.8f,4.01f,(7-6.86f)*S*0.8f,6.86f,25.0f);
    chk("изношенный электрод виден", calPhSlopePct(0)<90.0f);
  }

  printf("\n10) Целостность и покрытие\n");
  {
    calReset();
    calRegister("a",SK_PH,CAL_LINEAR); calRegister("b",SK_ORP,CAL_LINEAR);
    calTwoPoint("a",0.1f,4.0f,-0.1f,10.0f,25.0f);
    uint8_t reg=0,cal=0; calCoverage(reg,cal);
    chk("2 канала, 1 откалиброван", reg==2 && cal==1);
    chk("CRC корректен", calRecordIntact(calTable[0]));
    calTable[0].slope=999.0f;                       // порча
    chk("порча обнаружена", !calRecordIntact(calTable[0]));
  }

  printf("\n11) Защита от вырожденной калибровки\n");
  {
    calReset(); calRegister("ph",SK_PH,CAL_LINEAR);
    chk("одинаковые точки отвергнуты", !calTwoPoint("ph",0.1f,4.0f,0.1f,10.0f,25.0f));
    chk("NaN отвергнут", !calTwoPoint("ph",NAN,4.0f,-0.1f,10.0f,25.0f));
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
