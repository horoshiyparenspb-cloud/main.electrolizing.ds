// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// node_link.h — ПРОТОКОЛ ГЛАВНЫЙ <-> ОБЪЕДИНЁННЫЙ УЗЕЛ
// ----------------------------------------------------------------------------
// ТРЕБОВАНИЯ ТЗ: M-02, M-03, M-04, P-04, D-04, E-03.
//
// ЧТО ИЗМЕНИЛОСЬ ПРОТИВ BUILD 5
//   Было: узел шлёт измерения; БП висит на USB главного отдельным путём.
//   Стало (вариант B): один узел шлёт ОДИН кадр с измерениями И состоянием
//   БП, и принимает команды обоих классов — насосы и уставки питания.
//
// ПОЧЕМУ ЭТО НЕ ПРОСТО «ДОБАВИТЬ ПОЛЕЙ»
//   Команда БП опаснее команды насосу. Ошибочно поданное напряжение на
//   электролизёр — это ток через ячейку, газовыделение и нагрев мембраны.
//   Поэтому иерархия приоритетов расширена: у команд появился ранг, а не
//   только признак «разрешительная/запретительная», как было в Build 5.
//
// ТРИ РАНГА
//   RANK_SAFETY  — снятие напряжения, стоп насосов. Идут ВНЕ ОЧЕРЕДИ, НЕ
//                  стареют, НЕ требуют авторизации. Вытесняют всё остальное.
//   RANK_CONTROL — уставки БП, включение выхода. Требуют права, стареют по
//                  TTL, но обгоняют бытовые операции.
//   RANK_ROUTINE — пуск насоса, тарирование. Обычная очередь.
//
// АСИММЕТРИЯ СОХРАНЕНА ИЗ BUILD 5 И УСИЛЕНА
//   Несработавший стоп — авария. Несработавший пуск — неудобство.
//   Поэтому запретительные команды не имеют ни TTL, ни гейта по правам,
//   ни ограничения очереди. Это осознанное решение, а не упущение.
//
// СВЯЗЬ С P-04 (watchdog БП на стороне узла)
//   Протокол НЕ является средством безопасности. Если главный завис, команду
//   estop послать некому — поэтому узел обязан сам снять напряжение через
//   PSU_DEADMAN_MS без всякой команды. Здесь только транслируется «главный
//   жив», а решение принимает узел.
// ============================================================================
#pragma once

#define NODE_LINK_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

// ---------------------------------------------------------------------------
// Операции
// ---------------------------------------------------------------------------
enum NodeOp : uint8_t {
  NOP_NONE = 0,
  // --- безопасность: вне очереди, без авторизации, без TTL ---
  NOP_ESTOP_PSU,        // снять напряжение немедленно
  NOP_PUMP_STOP_ALL,    // остановить все насосы
  // --- управление БП ---
  NOP_PSU_OUTPUT_OFF,   // выключить выход (запретительная)
  NOP_PSU_SET_V,        // уставка напряжения
  NOP_PSU_SET_I,        // уставка тока
  NOP_PSU_OUTPUT_ON,    // включить выход
  // --- рутина ---
  NOP_PUMP_TEST,        // разовый пуск насоса
  NOP_PUMP_MODE,        // импульсный режим
  NOP_TARE,             // тарирование весов
  NOP_COUNT
};

static const char* NOP_NAME[NOP_COUNT] = {
  "none", "estop_psu", "pump_stop_all", "psu_output_off",
  "psu_set_v", "psu_set_i", "psu_output_on",
  "pump_test", "pump_mode", "tare"
};

enum CmdRank : uint8_t { RANK_SAFETY = 0, RANK_CONTROL = 1, RANK_ROUTINE = 2 };

/** Ранг операции. Единственное место, где задана иерархия. */
static CmdRank nopRank(uint8_t op) {
  switch (op) {
    case NOP_ESTOP_PSU:
    case NOP_PUMP_STOP_ALL:
    case NOP_PSU_OUTPUT_OFF:  return RANK_SAFETY;
    case NOP_PSU_SET_V:
    case NOP_PSU_SET_I:
    case NOP_PSU_OUTPUT_ON:   return RANK_CONTROL;
    default:                  return RANK_ROUTINE;
  }
}

/** Запретительная ли операция: не требует прав, не стареет.
 *  Отделено от ранга: OUTPUT_OFF имеет ранг SAFETY и запретителен,
 *  но SET_V ранга CONTROL — разрешительная. */
static bool nopIsProhibitive(uint8_t op) {
  return op == NOP_ESTOP_PSU || op == NOP_PUMP_STOP_ALL || op == NOP_PSU_OUTPUT_OFF;
}

/** Требует ли операция, чтобы опыт НЕ шёл. */
static bool nopNeedsIdle(uint8_t op) {
  return op == NOP_PUMP_TEST || op == NOP_TARE;
}

// ---------------------------------------------------------------------------
// Ограничения
// ---------------------------------------------------------------------------
#define NL_QUEUE_MAX    8
#define NL_HISTORY_MAX  8
#define NL_TTL_MS       10000u
#define NL_MAX_ATTEMPTS 5
#define NL_PUMP_COUNT   4
// Пределы уставок. Дублируются на узле: связь может исказить значение,
// а вышедший за предел БП успеет навредить до следующего кадра.
#define NL_VOLT_MAX     30.0f
#define NL_CURR_MAX     3.0f

struct NodeCmd {
  uint32_t id = 0;
  uint8_t  op = NOP_NONE;
  uint8_t  pump = 0;
  uint16_t sec = 0;
  uint16_t onSec = 0, offSec = 0;
  uint8_t  enable = 0;
  float    value = 0;          // уставка для psu_set_*
  uint32_t issuedMs = 0;
  uint8_t  attempts = 0;
};

struct CmdResult {
  uint32_t id = 0;
  uint8_t  op = NOP_NONE;
  uint8_t  ok = 0;
  uint8_t  duplicate = 0;
  char     err[32] = "";
};

static NodeCmd   nlQueue[NL_QUEUE_MAX];
static CmdResult nlHistory[NL_HISTORY_MAX];
static uint8_t   nlHistHead = 0, nlHistCount = 0;
static uint32_t  nlNextId = 1;
static uint32_t  nlIssued = 0, nlDone = 0, nlFailed = 0,
                 nlExpired = 0, nlDup = 0, nlRejected = 0;

static void nlInit() {
  for (uint8_t i = 0; i < NL_QUEUE_MAX; i++) nlQueue[i] = NodeCmd();
  nlHistHead = nlHistCount = 0;
  nlNextId = 1;
  nlIssued = nlDone = nlFailed = nlExpired = nlDup = nlRejected = 0;
}

static void nlPushHistory(const NodeCmd& c, bool ok, bool dup, const char* err) {
  CmdResult& r = nlHistory[nlHistHead];
  r.id = c.id; r.op = c.op; r.ok = ok ? 1 : 0; r.duplicate = dup ? 1 : 0;
  snprintf(r.err, sizeof(r.err), "%s", err ? err : "");
  nlHistHead = (uint8_t)((nlHistHead + 1) % NL_HISTORY_MAX);
  if (nlHistCount < NL_HISTORY_MAX) nlHistCount++;
}

static uint8_t nlDepth() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < NL_QUEUE_MAX; i++) if (nlQueue[i].id) n++;
  return n;
}

/** Снятие ожидающих разрешительных команд.
 *  Вызывается при аварийном стопе и старте опыта: иначе после снятия
 *  напряжения из очереди прилетит устаревшая уставка и включит выход. */
static uint8_t nlCancelPermissive(const char* why) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < NL_QUEUE_MAX; i++) {
    if (!nlQueue[i].id || nopIsProhibitive(nlQueue[i].op)) continue;
    nlPushHistory(nlQueue[i], false, false, why);
    nlRejected++;
    nlQueue[i] = NodeCmd();
    n++;
  }
  return n;
}

/** Ограничение уставки. Возвращает применённое значение. */
static float nlClampSetpoint(uint8_t op, float v) {
  if (op == NOP_PSU_SET_V) { if (v < 0) v = 0; if (v > NL_VOLT_MAX) v = NL_VOLT_MAX; }
  if (op == NOP_PSU_SET_I) { if (v < 0) v = 0; if (v > NL_CURR_MAX) v = NL_CURR_MAX; }
  return v;
}

/**
 * Постановка команды в очередь.
 * expRunning — идёт ли опыт (источник истины — главный).
 * Возвращает id или 0; причина отказа в err.
 */
static uint32_t nlEnqueue(uint8_t op, uint8_t pump, uint16_t sec,
                          uint8_t enable, uint16_t onSec, uint16_t offSec,
                          float value, bool expRunning,
                          char* err, size_t errLen) {
  auto fail = [&](const char* m) -> uint32_t {
    if (err && errLen) snprintf(err, errLen, "%s", m);
    nlRejected++;
    return 0u;
  };
  if (err && errLen) err[0] = 0;
  if (op == NOP_NONE || op >= NOP_COUNT) return fail("unknown op");
  if ((op == NOP_PUMP_TEST || op == NOP_PUMP_MODE) && pump >= NL_PUMP_COUNT)
    return fail("bad pump index");
  if (nopNeedsIdle(op) && expRunning) return fail("experiment running");

  // Уставки БП: NaN недопустим — он прошёл бы клампы и ушёл в SCPI.
  if ((op == NOP_PSU_SET_V || op == NOP_PSU_SET_I) && !isfinite(value))
    return fail("setpoint not finite");
  value = nlClampSetpoint(op, value);

  if (op == NOP_PUMP_TEST) { if (sec < 1) sec = 1; if (sec > 30) sec = 30; }
  if (op == NOP_PUMP_MODE) {
    if (onSec < 1) onSec = 1; if (offSec < 1) offSec = 1;
    if (onSec > 600) onSec = 600; if (offSec > 600) offSec = 600;
  }

  // Аварийные команды вытесняют всё ожидающее разрешительное.
  if (nopIsProhibitive(op)) nlCancelPermissive("cancelled by safety command");

  // Защита от двойного нажатия: одна ожидающая команда данного типа.
  if (!nopIsProhibitive(op)) {
    for (uint8_t i = 0; i < NL_QUEUE_MAX; i++)
      if (nlQueue[i].id && nlQueue[i].op == op && nlQueue[i].pump == pump)
        return fail("already queued");
  }

  for (uint8_t i = 0; i < NL_QUEUE_MAX; i++) {
    if (nlQueue[i].id) continue;
    NodeCmd& c = nlQueue[i];
    c.id = nlNextId++;
    c.op = op; c.pump = pump; c.sec = sec;
    c.enable = enable; c.onSec = onSec; c.offSec = offSec;
    c.value = value;
    c.issuedMs = millis(); c.attempts = 0;
    nlIssued++;
    return c.id;
  }
  return fail("queue full");
}

/** Снятие просроченных. Аварийные не стареют никогда. */
static void nlExpire() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < NL_QUEUE_MAX; i++) {
    NodeCmd& c = nlQueue[i];
    if (!c.id || nopIsProhibitive(c.op)) continue;
    bool old  = (now - c.issuedMs) > NL_TTL_MS;
    bool worn = c.attempts >= NL_MAX_ATTEMPTS;
    if (!old && !worn) continue;
    nlPushHistory(c, false, false, old ? "expired (no link)" : "no ack");
    nlExpired++;
    c = NodeCmd();
  }
}

/**
 * Выбор команды для отправки.
 * Порядок: сначала РАНГ (безопасность -> управление -> рутина),
 * внутри ранга — по возрасту.
 */
static NodeCmd* nlPick() {
  nlExpire();
  NodeCmd* best = nullptr;
  for (uint8_t i = 0; i < NL_QUEUE_MAX; i++) {
    NodeCmd& c = nlQueue[i];
    if (!c.id) continue;
    if (!best) { best = &c; continue; }
    CmdRank rc = nopRank(c.op), rb = nopRank(best->op);
    if (rc != rb) { if (rc < rb) best = &c; continue; }
    if (c.id < best->id) best = &c;
  }
  return best;
}

/** Фрагмент JSON для вставки в ACK. Пусто, если очередь пуста. */
static String nlAckFragment() {
  NodeCmd* c = nlPick();
  if (!c) return String("");
  c->attempts++;
  char buf[200];
  snprintf(buf, sizeof(buf),
    ",\"cmd\":{\"id\":%lu,\"op\":\"%s\",\"pump\":%u,\"sec\":%u,"
    "\"enable\":%u,\"on_sec\":%u,\"off_sec\":%u,\"value\":%.4f,\"try\":%u}",
    (unsigned long)c->id, NOP_NAME[c->op], (unsigned)c->pump, (unsigned)c->sec,
    (unsigned)c->enable, (unsigned)c->onSec, (unsigned)c->offSec,
    (double)c->value, (unsigned)c->attempts);
  return String(buf);
}

/** Приём подтверждения. Неизвестный id проглатывается молча:
 *  это ack команды, уже снятой по TTL, и шум в журнале не нужен. */
static bool nlApplyAck(uint32_t id, bool ok, bool duplicate, const char* err) {
  if (!id) return false;
  for (uint8_t i = 0; i < NL_QUEUE_MAX; i++) {
    NodeCmd& c = nlQueue[i];
    if (c.id != id) continue;
    nlPushHistory(c, ok, duplicate, err);
    if (duplicate) nlDup++;
    if (ok) nlDone++; else nlFailed++;
    c = NodeCmd();
    return true;
  }
  return false;
}

static String nlStatusJson() {
  char b[224];
  NodeCmd* p = nlPick();
  snprintf(b, sizeof(b),
    "{\"depth\":%u,\"pending_id\":%lu,\"pending_op\":\"%s\",\"pending_rank\":%u,"
    "\"issued\":%lu,\"done\":%lu,\"failed\":%lu,\"expired\":%lu,"
    "\"dup\":%lu,\"rejected\":%lu}",
    (unsigned)nlDepth(), (unsigned long)(p ? p->id : 0),
    p ? NOP_NAME[p->op] : "none", p ? (unsigned)nopRank(p->op) : 9,
    (unsigned long)nlIssued, (unsigned long)nlDone, (unsigned long)nlFailed,
    (unsigned long)nlExpired, (unsigned long)nlDup, (unsigned long)nlRejected);
  return String(b);
}
