// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// fiscal_log.h — ЖУРНАЛ СОБЫТИЙ С ПРОСЛЕЖИВАЕМОСТЬЮ
// ----------------------------------------------------------------------------
// Перенесён из Build 5 ПОСЛЕ РЕВИЗИИ.
//
// ЧТО СОХРАНЕНО (доказало работоспособность, менять нет причин)
//   * append-only: записи не переписываются и не удаляются;
//   * сквозной seq — не обнуляется никогда, даже при перезагрузке;
//   * bootId — идентификатор сессии включения;
//   * CRC32 каждой записи;
//   * ЧЕСТНОЕ ts=0, когда времени нет: пустое поле вместо фиктивной даты.
//     Событие достоверно по порядку (seq), но не привязано к календарю.
//
// ЧТО ДОБАВЛЕНО
//
// 1) РОТАЦИЯ ПО МЕСЯЦАМ: fiscal-2026-08.csv вместо одного fiscal.csv.
//    Обоснование — НЕ объём. Расчёт: ~15 записей в сутки по ~140 Б даёт
//    748 КБ за год, 3.7 МБ за пять лет — для SD это ничто.
//    Настоящая причина в СКОРОСТИ ОТКРЫТИЯ: FAT32 при дозаписи открывает
//    файл и ищет конец. На файле в сотни тысяч строк задержка растёт, а
//    запись происходит в момент аварийного останова, когда медлить нельзя.
//    Побочные выгоды: помесячная выгрузка на ПК, повреждение одного файла
//    не теряет весь архив.
//
// 2) СОБЫТИЕ СМЕНЫ СОСТАВА КАНАЛОВ (требование E-05).
//    Датчики докупаются постепенно и снимаются на поверку. Без записи об
//    установке или снятии в архиве необъяснимо, почему величина вдруг
//    появилась или исчезла — это выглядит как сбой, а не как работа.
//
// ТЕРМИНОЛОГИЯ, ВАЖНАЯ ДЛЯ ДОКУМЕНТОВ
//   CRC32 даёт tamper-EVIDENCE (обнаружение изменений), а НЕ tamper-PROOF
//   (предотвращение). Любая правка ломает сумму и будет замечена, но
//   пересчитать её может кто угодно. Для настоящей защиты нужна подпись
//   ключом, которого на устройстве безопасно хранить негде.
// ============================================================================
#pragma once

#define FISCAL_LOG_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>

enum FiscalEvent : uint8_t {
  FE_EXPERIMENT = 0,   // завершён опыт
  FE_CALIBRATION,      // выполнена калибровка канала
  FE_SAFETY_TRIP,      // сработала технологическая блокировка
  FE_BOOT,             // включение контроллера
  FE_TIME_SET,         // установлено время (аудит шкалы)
  FE_EQUIP_CHANGE,     // BUILD6: состав датчиков изменился (E-05)
  FE_PSU_DEADMAN,      // BUILD6: узел снял напряжение автономно (P-04)
  // --- события, введённые вместе с обязательным титрованием ---
  // Ввод данных титрования меняет ЧИСЛОВОЙ РЕЗУЛЬТАТ уже закрытого опыта:
  // концентрация по приборам отличается от истинной в десятки раз.
  // Значит это действие того же веса, что калибровка, и оно обязано
  // попадать в журнал с подписью оператора и меткой времени.
  FE_TITRATION,        // введены данные титрования (исходное/конечное/точка)
  FE_SAMPLE_TAKEN,     // отобрана проба: объём изъят из системы
  FE_DIAG_RUN,         // выполнен диагностический прогон
  FE_REPORT_ISSUED,    // выпущен полный отчёт
  FE_RUN_VOID,         // опыт признан недействительным
  FE_EVENT_COUNT
};

static const char* FE_NAME[FE_EVENT_COUNT] = {
  "experiment", "calibration", "safety_trip", "boot",
  "time_set", "equip_change", "psu_deadman",
  "titration", "sample_taken", "diag_run", "report_issued", "run_void"
};

#pragma pack(push, 1)
struct FiscalRecord {
  uint32_t seq;          // сквозной монотонный номер
  uint32_t bootId;       // сессия включения
  uint32_t tsUnix;       // реальное время; 0 = неизвестно
  uint32_t upMs;         // millis() — порядок внутри сессии
  uint8_t  event;
  uint8_t  noTime;       // 1 = время было неизвестно
  uint8_t  powerLoss;    // опыт закрыт как прерванный по питанию
  uint8_t  _pad;
  char     preset[16];
  char     reason[32];
  uint32_t durationS;
  double   chargeC, energyWh, volumeL;
  uint32_t crc;
};
#pragma pack(pop)

static uint32_t fiscalSeq = 0;
static uint32_t fiscalBootId = 0;
static uint32_t fiscalWrites = 0, fiscalErrors = 0;
static bool     fiscalSdOk = false;
static char     fiscalCurFile[32] = "";

/** CRC32 записи. calCrc32 объявлена в calibration.h — единая реализация. */
/** CRC32 (IEEE 802.3). Своя копия — см. пояснение в fiscalRecCrc(). */
static uint32_t fiscalCrc32(const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= p[i];
    for (uint8_t b = 0; b < 8; b++)
      crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
  }
  return ~crc;
}

static uint32_t fiscalRecCrc(const FiscalRecord& r) {
  // ИСПРАВЛЕНО ПРИ ПЕРВОЙ НАСТОЯЩЕЙ СБОРКЕ: та же скрытая зависимость от
  // calibration.h, что была в auth_roles.h. Модуль обязан работать
  // независимо от порядка включения заголовков, поэтому CRC своя.
  return fiscalCrc32(&r, sizeof(FiscalRecord) - sizeof(uint32_t));
}
static bool fiscalRecIntact(const FiscalRecord& r) { return r.crc == fiscalRecCrc(r); }

/**
 * Имя файла по времени: fiscal-YYYY-MM.csv.
 * Если время неизвестно (RTC нет), пишем в fiscal-notime.csv — смешивать
 * записи без даты с датированными нельзя: при разборе архива они выглядели
 * бы как относящиеся к тому же месяцу.
 */
static void fiscalFileName(uint32_t tsUnix, char* out, size_t outLen) {
  if (!out || !outLen) return;
  if (tsUnix == 0) {
    snprintf(out, outLen, "/fiscal-notime.csv");
    return;
  }
  uint16_t Y; uint8_t Mo, D, h, mi, s;
  fromUnix(tsUnix, Y, Mo, D, h, mi, s);
  snprintf(out, outLen, "/fiscal-%04u-%02u.csv", (unsigned)Y, (unsigned)Mo);
}

/** Сменился ли файл — признак необходимости записать заголовок CSV. */
static bool fiscalFileChanged(uint32_t tsUnix) {
  char name[32];
  fiscalFileName(tsUnix, name, sizeof(name));
  return strncmp(name, fiscalCurFile, sizeof(fiscalCurFile)) != 0;
}

static const char* FISCAL_HDR =
  "seq,boot,ts_unix,iso,up_ms,event,preset,reason,dur_s,charge_c,energy_wh,volume_l,power_loss,crc";

/** Формирование строки CSV. Отделено от файловых операций ради тестов:
 *  формат журнала — часть метрологического документа, и проверять его
 *  нужно без SD-карты. */
static void fiscalFormatRow(const FiscalRecord& r, char* out, size_t outLen) {
  char iso[24] = "";
  if (r.tsUnix) isoFromUnix(r.tsUnix, iso, sizeof(iso));
  snprintf(out, outLen,
    "%lu,%lu,%lu,%s,%lu,%s,%s,%s,%lu,%.3f,%.4f,%.4f,%u,%08lX",
    (unsigned long)r.seq, (unsigned long)r.bootId,
    (unsigned long)r.tsUnix, iso, (unsigned long)r.upMs,
    FE_NAME[r.event < FE_EVENT_COUNT ? r.event : 0],
    r.preset, r.reason, (unsigned long)r.durationS,
    r.chargeC, r.energyWh, r.volumeL,
    (unsigned)r.powerLoss, (unsigned long)r.crc);
}

/** Сборка записи. Время и seq проставляются здесь, а не вызывающим:
 *  иначе порядок нумерации зависел бы от дисциплины вызова. */
static FiscalRecord fiscalMake(uint8_t event, const char* preset, const char* reason,
                               uint32_t durationS, double chargeC, double energyWh,
                               double volumeL, bool powerLoss,
                               uint32_t tsUnix, uint32_t upMs) {
  FiscalRecord r;
  memset(&r, 0, sizeof(r));
  r.seq = ++fiscalSeq;
  r.bootId = fiscalBootId;
  r.tsUnix = tsUnix;
  r.noTime = (tsUnix == 0) ? 1 : 0;
  r.upMs = upMs;
  r.event = event;
  r.powerLoss = powerLoss ? 1 : 0;
  snprintf(r.preset, sizeof(r.preset), "%s", preset ? preset : "");
  snprintf(r.reason, sizeof(r.reason), "%s", reason ? reason : "");
  r.durationS = durationS;
  r.chargeC = chargeC; r.energyWh = energyWh; r.volumeL = volumeL;
  r.crc = fiscalRecCrc(r);
  return r;
}

/**
 * Описание смены состава оборудования (E-05).
 * Маски каналов превращаются в человекочитаемую причину: «+2 -1» без
 * расшифровки при разборе архива через год ничего не скажет.
 */
static void fiscalEquipReason(uint16_t added, uint16_t removed,
                              char* out, size_t outLen) {
  uint8_t na = 0, nr = 0;
  for (uint8_t i = 0; i < 16; i++) {
    if (added   & (1u << i)) na++;
    if (removed & (1u << i)) nr++;
  }
  if (na && nr)      snprintf(out, outLen, "mounted %u, removed %u", na, nr);
  else if (na)       snprintf(out, outLen, "mounted %u sensor(s)", na);
  else if (nr)       snprintf(out, outLen, "removed %u sensor(s)", nr);
  else               snprintf(out, outLen, "no change");
}

#ifdef ARDUINO
#include <Preferences.h>
#include <FS.h>
#include <SD_MMC.h>

static Preferences prefsFiscal;

static void fiscalCounterLoad() {
  prefsFiscal.begin("elxfis", false);
  fiscalSeq    = prefsFiscal.getUInt("seq", 0);
  fiscalBootId = prefsFiscal.getUInt("boot", 0) + 1;
  prefsFiscal.putUInt("boot", fiscalBootId);
  prefsFiscal.end();
}
static void fiscalCounterSave() {
  prefsFiscal.begin("elxfis", false);
  prefsFiscal.putUInt("seq", fiscalSeq);
  prefsFiscal.end();
}

static bool fiscalSdMount() {
  fiscalSdOk = SD_MMC.begin();
  if (!fiscalSdOk) {
    // Отсутствие SD — деградированный, но ЧЕСТНЫЙ режим: журнал ведётся
    // только в оперативной сводке, и оператор об этом знает.
    Serial.println("[FISCAL] SD не смонтирована -> журнал только в памяти");
  }
  return fiscalSdOk;
}

static bool fiscalSdAppend(const FiscalRecord& r) {
  if (!fiscalSdOk) return false;
  char name[32];
  fiscalFileName(r.tsUnix, name, sizeof(name));

  bool isNew = !SD_MMC.exists(name);
  File f = SD_MMC.open(name, isNew ? FILE_WRITE : FILE_APPEND);
  if (!f) { fiscalErrors++; return false; }
  if (isNew) {
    f.println(FISCAL_HDR);
    Serial.printf("[FISCAL] новый файл журнала: %s\n", name);
  }
  char row[320];
  fiscalFormatRow(r, row, sizeof(row));
  f.println(row);
  f.close();
  snprintf(fiscalCurFile, sizeof(fiscalCurFile), "%s", name);
  fiscalWrites++;
  return true;
}

static FiscalRecord fiscalWrite(uint8_t event, const char* preset, const char* reason,
                                uint32_t durationS, double chargeC, double energyWh,
                                double volumeL, bool powerLoss) {
  FiscalRecord r = fiscalMake(event, preset, reason, durationS,
                              chargeC, energyWh, volumeL, powerLoss,
                              nowUnix(), millis());
  fiscalSdAppend(r);
  fiscalCounterSave();
  Serial.printf("[FISCAL] #%lu %s '%s'%s\n",
                (unsigned long)r.seq, FE_NAME[event < FE_EVENT_COUNT ? event : 0],
                r.reason, r.noTime ? " (NO TIME)" : "");
  return r;
}

/** Запись о смене состава датчиков (E-05). */
static void fiscalEquipChange(uint16_t added, uint16_t removed) {
  if (!added && !removed) return;
  char reason[32];
  fiscalEquipReason(added, removed, reason, sizeof(reason));
  fiscalWrite(FE_EQUIP_CHANGE, "", reason, 0, 0, 0, 0, false);
}

static String fiscalStatusJson() {
  char b[192];
  snprintf(b, sizeof(b),
    "{\"sd\":%s,\"seq\":%lu,\"boot\":%lu,\"writes\":%lu,\"errors\":%lu,\"file\":\"%s\"}",
    fiscalSdOk ? "true" : "false", (unsigned long)fiscalSeq,
    (unsigned long)fiscalBootId, (unsigned long)fiscalWrites,
    (unsigned long)fiscalErrors, fiscalCurFile);
  return String(b);
}
#endif // ARDUINO
