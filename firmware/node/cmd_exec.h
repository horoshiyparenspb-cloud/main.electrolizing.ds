// [build6.00] Electrolyzer Na2SO4 — Build 6 / объединённый узел
// ============================================================================
// cmd_exec.h — ИСПОЛНИТЕЛЬ КОМАНД ГЛАВНОГО (парный к main/node_link.h)
// ----------------------------------------------------------------------------
// ТРЕБОВАНИЯ ТЗ: M-04, P-03, P-07.
//
// *** ЗАЩИТА ОТ ПОВТОРНОГО ИСПОЛНЕНИЯ — ГЛАВНОЕ ЗДЕСЬ ***
// Доставка ненадёжна в обе стороны. Реальный сценарий, наблюдавшийся в Build 5:
//     кадр N   : узел -> телеметрия;  главный -> ACK с cmd id=7
//                узел исполняет id=7
//     кадр N+1 : узел -> cmd_ack id=7 ... ПАКЕТ ПОТЕРЯН
//                главный не получил подтверждения и выдаёт id=7 снова
// Без защиты команда исполняется дважды. Для пуска насоса это неприятно,
// для команды БП — опасно.
//
// ПОЧЕМУ КОЛЬЦО ИЗ 8 ID, А НЕ ОДНО ЧИСЛО
// Первая версия в Build 5 помнила только последний id и ломалась на гонке:
//     id=5 (пуск) исполнен, ack потерян -> главный держит 5 в очереди
//     оператор жмёт СТОП -> id=6, ранга SAFETY, идёт ВНЕ ОЧЕРЕДИ
//     lastExecId := 6
//     главный повторяет id=5 -> насос идёт СРАЗУ ПОСЛЕ нажатия «Стоп»
// Дефект был найден разбором сценария и подтверждён откатом. Кольцо на 8
// идентификаторов закрывает любое перемешивание в пределах глубины очереди.
//
// ОТКАЗЫ НЕ ЗАПОМИНАЮТСЯ
// Помечается исполненной только УСПЕШНАЯ команда. Отказ («идёт опыт», «нет
// пина») можно и нужно повторить — условия могли измениться, а повторный
// отказ безвреден в отличие от повторного пуска.
//
// ВТОРОЙ РУБЕЖ ОСТАЁТСЯ
// Гейты проверяются и на главном (источник истины о состоянии опыта), и здесь.
// Дублирование намеренно: главный мог быть старой версии или потерять
// состояние. Узел — последний рубеж перед железом.
// ============================================================================
#pragma once

#define CMD_EXEC_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#define CX_SEEN_MAX 8
#define CX_PUMP_COUNT 4

// --- журнал недавно исполненных id (см. шапку) ---
static uint32_t cxSeenIds[CX_SEEN_MAX] = { 0 };
static uint8_t  cxSeenHead = 0;

static bool cxAlreadyExecuted(uint32_t id) {
  for (uint8_t i = 0; i < CX_SEEN_MAX; i++) if (cxSeenIds[i] == id) return true;
  return false;
}
static void cxMarkExecuted(uint32_t id) {
  cxSeenIds[cxSeenHead] = id;
  cxSeenHead = (uint8_t)((cxSeenHead + 1) % CX_SEEN_MAX);
}

// --- состояние подтверждения ---
static uint32_t cxAckId  = 0;
static bool     cxAckOk  = false;
static bool     cxAckDup = false;
static char     cxAckErr[32] = "";
static uint32_t cxExecCount = 0, cxDupCount = 0, cxRejectCount = 0;

static void cxSetAck(uint32_t id, bool ok, bool dup, const char* err) {
  cxAckId = id; cxAckOk = ok; cxAckDup = dup;
  snprintf(cxAckErr, sizeof(cxAckErr), "%s", err ? err : "");
}

// ---------------------------------------------------------------------------
// Разбор объекта команды из ответа главного.
// Вырезаем именно объект "cmd":{...}, а не ищем поля по всему телу:
// в Build 5 поле "id" верхнего уровня уводило парсер не туда.
// ---------------------------------------------------------------------------
static bool cxExtractCmdObject(const char* body, char* out, size_t outLen) {
  if (!body || !out || !outLen) return false;
  const char* p = strstr(body, "\"cmd\":{");
  if (!p) return false;
  const char* start = p + 6;              // на открывающую скобку
  int depth = 0;
  const char* q = start;
  while (*q) {
    if (*q == '{') depth++;
    else if (*q == '}') {
      depth--;
      if (!depth) {
        size_t n = (size_t)(q - start + 1);
        if (n >= outLen) return false;
        memcpy(out, start, n);
        out[n] = 0;
        return true;
      }
    }
    q++;
  }
  return false;                            // обрезанный пакет — не исполняем
}

/** Целое по ключу. Ищем "key": с кавычкой и двоеточием, чтобы "sec"
 *  не совпал с "on_sec". */
static long cxJsonInt(const char* obj, const char* key, long def) {
  if (!obj || !key) return def;
  char pat[32];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char* p = strstr(obj, pat);
  if (!p) return def;
  p += strlen(pat);
  while (*p == ' ') p++;
  char* end = nullptr;
  long v = strtol(p, &end, 10);
  return (end == p) ? def : v;
}

/** Вещественное по ключу — для уставок БП. */
static float cxJsonFloat(const char* obj, const char* key, float def) {
  if (!obj || !key) return def;
  char pat[32];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char* p = strstr(obj, pat);
  if (!p) return def;
  p += strlen(pat);
  while (*p == ' ') p++;
  char* end = nullptr;
  float v = strtof(p, &end);
  return (end == p) ? def : v;
}

/** Строка по ключу. */
static bool cxJsonStr(const char* obj, const char* key, char* out, size_t outLen) {
  if (!obj || !key || !out || !outLen) return false;
  char pat[32];
  snprintf(pat, sizeof(pat), "\"%s\":\"", key);
  const char* p = strstr(obj, pat);
  if (!p) return false;
  p += strlen(pat);
  const char* e = strchr(p, '"');
  if (!e) return false;
  size_t n = (size_t)(e - p);
  if (!n || n >= outLen) return false;
  memcpy(out, p, n);
  out[n] = 0;
  return true;
}

// ---------------------------------------------------------------------------
// Результат исполнения — возвращается вызывающему, который трогает железо.
// Разделение сделано ради тестируемости: логика решений проверяется на хосте,
// а работа с реле и SCPI остаётся в скетче.
// ---------------------------------------------------------------------------
enum CxAction : uint8_t {
  CXA_NONE = 0,
  CXA_PSU_ESTOP,        // немедленно OUTP OFF
  CXA_PSU_OUTPUT,       // включить/выключить выход (arg1: 1/0)
  CXA_PSU_SET_VOLT,     // уставка напряжения (fval)
  CXA_PSU_SET_CURR,     // уставка тока (fval)
  CXA_PUMP_STOP_ALL,
  CXA_PUMP_TEST,        // arg1 = насос, arg2 = секунды
  CXA_PUMP_MODE,        // arg1 = насос, arg2 = вкл, arg3/arg4 = on/off сек
  CXA_TARE,
};

struct CxDecision {
  uint8_t  action = CXA_NONE;
  uint8_t  arg1 = 0, arg2 = 0;
  uint16_t arg3 = 0, arg4 = 0;
  float    fval = 0;
  bool     execute = false;      // нужно ли трогать железо
  uint32_t id = 0;
};

/**
 * Разбор и принятие решения по команде.
 *
 * pumpsLocked   — идёт опыт (флаг из того же ACK);
 * outputAllowed — разрешено ли включать выход (из psu_deadman);
 * weightValid   — есть ли показания весов (для тары).
 *
 * Возвращает true, если команда была в ответе.
 */
static bool cxHandleAck(const char* body, bool pumpsLocked,
                        bool outputAllowed, bool weightValid,
                        CxDecision& out) {
  out = CxDecision();

  char obj[256];
  bool haveObj = cxExtractCmdObject(body, obj, sizeof(obj));
  long id = haveObj ? cxJsonInt(obj, "id", 0) : 0;

  // Главный перестал слать команду с нашим id -> подтверждение принято.
  // Иначе cmd_ack висел бы в каждом кадре вечно.
  if (cxAckId && (uint32_t)id != cxAckId) cxAckId = 0;

  if (!haveObj || id <= 0) return false;

  char op[24];
  if (!cxJsonStr(obj, "op", op, sizeof(op))) return false;
  out.id = (uint32_t)id;

  // --- защита от повторного исполнения ---
  if (cxAlreadyExecuted((uint32_t)id)) {
    cxDupCount++;
    cxSetAck((uint32_t)id, true, true, "");
    return true;                       // execute остаётся false
  }

  long  pump   = cxJsonInt(obj, "pump", 0);
  long  sec    = cxJsonInt(obj, "sec", 3);
  long  enable = cxJsonInt(obj, "enable", 0);
  long  onSec  = cxJsonInt(obj, "on_sec", 0);
  long  offSec = cxJsonInt(obj, "off_sec", 0);
  float value  = cxJsonFloat(obj, "value", NAN);

  bool ok = false;
  const char* err = "";

  if (!strcmp(op, "estop_psu")) {
    out.action = CXA_PSU_ESTOP; ok = true;           // проходит всегда
  } else if (!strcmp(op, "pump_stop_all")) {
    out.action = CXA_PUMP_STOP_ALL; ok = true;       // проходит всегда
  } else if (!strcmp(op, "psu_output_off")) {
    out.action = CXA_PSU_OUTPUT; out.arg1 = 0; ok = true;
  } else if (!strcmp(op, "psu_output_on")) {
    // Второй рубеж: после срабатывания deadman включать выход нельзя,
    // даже если главный об этом не знает.
    if (!outputAllowed) err = "output locked by deadman";
    else { out.action = CXA_PSU_OUTPUT; out.arg1 = 1; ok = true; }
  } else if (!strcmp(op, "psu_set_v") || !strcmp(op, "psu_set_i")) {
    if (!isfinite(value)) err = "setpoint not finite";
    else {
      out.action = (!strcmp(op, "psu_set_v")) ? CXA_PSU_SET_VOLT : CXA_PSU_SET_CURR;
      out.fval = value; ok = true;
    }
  } else if (!strcmp(op, "pump_test")) {
    if (pumpsLocked)                    err = "pumps locked";
    else if (pump < 0 || pump >= CX_PUMP_COUNT) err = "bad pump";
    else {
      if (sec < 1) sec = 1;
      if (sec > 30) sec = 30;           // потолок дублируем локально
      out.action = CXA_PUMP_TEST; out.arg1 = (uint8_t)pump;
      out.arg2 = (uint8_t)sec; ok = true;
    }
  } else if (!strcmp(op, "pump_mode")) {
    if (pumpsLocked && enable)          err = "pumps locked";
    else if (pump < 0 || pump >= CX_PUMP_COUNT) err = "bad pump";
    else {
      out.action = CXA_PUMP_MODE; out.arg1 = (uint8_t)pump;
      out.arg2 = (uint8_t)(enable ? 1 : 0);
      out.arg3 = (uint16_t)onSec; out.arg4 = (uint16_t)offSec;
      ok = true;
    }
  } else if (!strcmp(op, "tare")) {
    if (pumpsLocked)      err = "pumps locked";
    else if (!weightValid) err = "no weight reading";
    else { out.action = CXA_TARE; ok = true; }
  } else {
    err = "unknown op";
  }

  if (ok) {
    cxMarkExecuted((uint32_t)id);
    cxExecCount++;
    out.execute = true;
  } else {
    cxRejectCount++;
    out.action = CXA_NONE;
  }
  cxSetAck((uint32_t)id, ok, false, err);
  return true;
}

/** Фрагмент подтверждения для телеметрии. */
static void cxAckFragment(char* out, size_t outLen) {
  if (!out || !outLen) return;
  if (!cxAckId) { out[0] = 0; return; }
  snprintf(out, outLen,
    ",\"cmd_ack\":{\"id\":%lu,\"ok\":%s,\"dup\":%s,\"err\":\"%s\"}",
    (unsigned long)cxAckId, cxAckOk ? "true" : "false",
    cxAckDup ? "true" : "false", cxAckErr);
}

static void cxReset() {
  for (uint8_t i = 0; i < CX_SEEN_MAX; i++) cxSeenIds[i] = 0;
  cxSeenHead = 0; cxAckId = 0; cxAckOk = cxAckDup = false; cxAckErr[0] = 0;
  cxExecCount = cxDupCount = cxRejectCount = 0;
}
