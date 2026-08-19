// [build6.00] Фискальный журнал: ротация по месяцам и событие смены состава.
// Формат журнала — часть метрологического документа, поэтому проверяется
// без SD-карты.
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstddef>
#include <cmath>
static int fails=0;
static void chk(const char*n,bool ok){printf("  [%s] %s\n",ok?"PASS":"FAIL",n);if(!ok)fails++;}

#include "../../firmware/main/calibration.h"   // calCrc32
// минимальные зависимости от rtc_time
static void fromUnix(uint32_t t,uint16_t&Y,uint8_t&Mo,uint8_t&D,uint8_t&h,uint8_t&mi,uint8_t&s){
  uint32_t days=t/86400, rem=t%86400;
  h=(uint8_t)(rem/3600); mi=(uint8_t)((rem%3600)/60); s=(uint8_t)(rem%60);
  int32_t z=(int32_t)days+719468;
  int32_t era=(z>=0?z:z-146096)/146097;
  uint32_t doe=(uint32_t)(z-era*146097);
  uint32_t yoe=(doe-doe/1460+doe/36524-doe/146096)/365;
  int32_t y=(int32_t)yoe+era*400;
  uint32_t doy=doe-(365*yoe+yoe/4-yoe/100);
  uint32_t mp=(5*doy+2)/153;
  D=(uint8_t)(doy-(153*mp+2)/5+1);
  Mo=(uint8_t)(mp+(mp<10?3:-9));
  Y=(uint16_t)(y+(Mo<=2));
}
static void isoFromUnix(uint32_t t,char*out,size_t len){
  uint16_t Y;uint8_t Mo,D,h,mi,s; fromUnix(t,Y,Mo,D,h,mi,s);
  snprintf(out,len,"%04u-%02u-%02uT%02u:%02u:%02uZ",Y,Mo,D,h,mi,s);
}
#include "../../firmware/main/fiscal_log.h"

int main(){
  char buf[64];
  printf("=== BUILD6 ФИСКАЛЬНЫЙ ЖУРНАЛ ===\n\n");

  printf("1) Ротация по месяцам\n");
  {
    // 2026-08-06 12:00:00 UTC
    fiscalFileName(1786032000u, buf, sizeof(buf));
    printf("       %s\n", buf);
    chk("имя содержит год-месяц", strstr(buf,"2026-08")!=nullptr);
    // следующий месяц -> другой файл
    char b2[64]; fiscalFileName(1786032000u+31u*86400u, b2, sizeof(b2));
    printf("       через 31 день: %s\n", b2);
    chk("файл сменился", strcmp(buf,b2)!=0);
    printf("       (причина ротации — не объём: 15 записей/сутки дают\n");
    printf("        748 КБ за год. Дело в задержке открытия большого файла\n");
    printf("        при аварийной записи, когда медлить нельзя)\n");
  }

  printf("\n2) ЧЕСТНОСТЬ: записи без времени отделены\n");
  {
    fiscalFileName(0, buf, sizeof(buf));
    printf("       ts=0 -> %s\n", buf);
    chk("отдельный файл для записей без времени", strstr(buf,"notime")!=nullptr);
    printf("       (смешивать с датированными нельзя: при разборе архива\n");
    printf("        они выглядели бы относящимися к тому же месяцу)\n");
  }

  printf("\n3) Смена файла обнаруживается\n");
  {
    snprintf(fiscalCurFile,sizeof(fiscalCurFile),"/fiscal-2026-08.csv");
    chk("тот же месяц — не менять", !fiscalFileChanged(1786032000u));
    chk("другой месяц — сменить", fiscalFileChanged(1786032000u+31u*86400u));
  }

  printf("\n4) Сквозной seq не обнуляется\n");
  {
    fiscalSeq=0; fiscalBootId=7;
    FiscalRecord a=fiscalMake(FE_BOOT,"","boot",0,0,0,0,false,1786032000u,1000);
    FiscalRecord b=fiscalMake(FE_EXPERIMENT,"P1","done",600,120.0,2.5,0.6,false,1786032100u,2000);
    chk("seq растёт", a.seq==1 && b.seq==2);
    chk("bootId сохранён", a.bootId==7 && b.bootId==7);
    // имитация перезагрузки: seq продолжается, bootId меняется
    fiscalBootId=8;
    FiscalRecord c=fiscalMake(FE_BOOT,"","boot",0,0,0,0,false,1786032200u,10);
    chk("после перезагрузки seq продолжился", c.seq==3);
    chk("bootId изменился", c.bootId==8);
    printf("       (порядок событий восстановим даже без RTC)\n");
  }

  printf("\n5) Честное ts=0 вместо фиктивной даты\n");
  {
    FiscalRecord r=fiscalMake(FE_BOOT,"","boot",0,0,0,0,false,0,500);
    chk("флаг noTime выставлен", r.noTime==1);
    char row[320]; fiscalFormatRow(r,row,sizeof(row));
    printf("       %s\n", row);
    chk("поле ISO пустое", strstr(row,",,")!=nullptr);
    chk("фиктивной даты нет", strstr(row,"1970")==nullptr);
  }

  printf("\n6) CRC32: обнаружение изменений\n");
  {
    FiscalRecord r=fiscalMake(FE_EXPERIMENT,"P1","ok",600,120.0,2.5,0.6,false,1786032000u,1000);
    chk("свежая запись цела", fiscalRecIntact(r));
    r.chargeC=999.0;                       // правка задним числом
    chk("подмена обнаружена", !fiscalRecIntact(r));
    printf("       (это tamper-EVIDENCE, а НЕ tamper-proof:\n");
    printf("        сумму может пересчитать кто угодно)\n");
  }

  printf("\n7) E-05: событие смены состава датчиков\n");
  {
    fiscalEquipReason(0b0011,0,buf,sizeof(buf));
    printf("       установили 2: '%s'\n",buf);
    chk("установка описана", strstr(buf,"mounted 2")!=nullptr);
    fiscalEquipReason(0,0b0100,buf,sizeof(buf));
    printf("       сняли 1: '%s'\n",buf);
    chk("снятие описано", strstr(buf,"removed 1")!=nullptr);
    fiscalEquipReason(0b0001,0b0010,buf,sizeof(buf));
    chk("одновременно", strstr(buf,"mounted 1")&&strstr(buf,"removed 1"));
    fiscalEquipReason(0,0,buf,sizeof(buf));
    chk("нет изменений", strstr(buf,"no change")!=nullptr);
    printf("       (без этой записи в архиве необъяснимо, почему величина\n");
    printf("        появилась или исчезла — выглядит как сбой)\n");
  }

  printf("\n8) Новые типы событий Build 6\n");
  {
    chk("смена состава", !strcmp(FE_NAME[FE_EQUIP_CHANGE],"equip_change"));
    chk("автономный стоп БП", !strcmp(FE_NAME[FE_PSU_DEADMAN],"psu_deadman"));
    FiscalRecord r=fiscalMake(FE_PSU_DEADMAN,"","main silent 5s",0,0,0,0,false,1786032000u,5000);
    char row[320]; fiscalFormatRow(r,row,sizeof(row));
    chk("попадает в CSV", strstr(row,"psu_deadman")!=nullptr);
  }

  printf("\n9) Формат CSV пригоден для разбора\n");
  {
    FiscalRecord r=fiscalMake(FE_EXPERIMENT,"Preset 1","user stop",3600,
                              1200.5,25.75,1.5,true,1786032000u,123456);
    char row[320]; fiscalFormatRow(r,row,sizeof(row));
    printf("       %s\n", row);
    int commas=0; for(const char*p=row;*p;p++) if(*p==',') commas++;
    int hdr=0; for(const char*p=FISCAL_HDR;*p;p++) if(*p==',') hdr++;
    chk("число полей совпадает с заголовком", commas==hdr);
    chk("признак потери питания записан", strstr(row,",1,")!=nullptr);
  }

  printf("\n=== %s ===\n", fails?"ЕСТЬ ОТКАЗЫ":"ВСЕ ПРОВЕРКИ ПРОЙДЕНЫ");
  return fails?1:0;
}
