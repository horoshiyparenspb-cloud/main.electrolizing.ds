// [build6.00] Electrolyzer Na2SO4 — Build 6 / объединённый узел
// ============================================================================
// psu_deadman.h — АВТОНОМНОЕ СНЯТИЕ НАПРЯЖЕНИЯ ПРИ ПОТЕРЕ ГЛАВНОГО
// ----------------------------------------------------------------------------
// ТРЕБОВАНИЕ ТЗ: P-04. Не опция.
//
// ЗАЧЕМ. Электролизёр под током без надзора недопустим. Если главный завис,
// перезагрузился или потерял сеть, послать команду «снять напряжение» некому:
// протокол в этот момент мёртв. Значит решение обязан принять сам узел,
// у которого есть физический доступ к БП.
//
// ПОЧЕМУ ЭТО НЕ ЧАСТЬ ПРОТОКОЛА
//   Средство безопасности не может зависеть от работоспособности того канала,
//   отказ которого оно предотвращает. Здесь нет ни команд, ни очередей —
//   только таймер и прямой вызов SCPI. Единственное, что приходит извне, —
//   отметка «главный жив», и её отсутствие само по себе является сигналом.
//
// ПОЧЕМУ 5 СЕКУНД
//   Телеметрия идёт 1 Гц. Одиночная потеря кадра — норма (замер Build 5:
//   до 2 % при исправной сети). Пять пропусков подряд означают, что канал
//   действительно мёртв, а не икнул. При токе 1 А и 5 с через ячейку пройдёт
//   5 Кл — около 0.026 ммоль NaOH: пренебрежимо мало для процесса и заведомо
//   безопасно, тогда как 30-60 с уже дают заметное газовыделение.
//
// ЧТО ПРОИСХОДИТ ПОСЛЕ СРАБАТЫВАНИЯ
//   Напряжение снимается, факт фиксируется, и выход НЕ включается сам при
//   восстановлении связи. Требуется явная команда оператора: автоматический
//   возврат под ток после аварии — грубая ошибка, оператор может быть
//   у разобранной ячейки.
// ============================================================================
#pragma once

#define PSU_DEADMAN_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>

// Порог молчания главного. См. обоснование в шапке.
#define PSU_DEADMAN_MS        5000u
// Предупреждение оператору до срабатывания — чтобы отказ не был внезапным.
#define PSU_DEADMAN_WARN_MS   3000u

enum DeadmanState : uint8_t {
  DM_OK = 0,        // главный на связи
  DM_WARN,          // молчит дольше WARN, но ещё не порог
  DM_TRIPPED,       // сработал: напряжение снято
  DM_LOCKED         // ждём явной команды оператора на возврат
};

static const char* DM_STATE_NAME[4] = { "ok", "warn", "tripped", "locked" };

struct DeadmanCtx {
  uint32_t lastSeenMs   = 0;    // когда главный последний раз подтвердил кадр
  uint8_t  state        = DM_OK;
  uint32_t tripCount    = 0;
  uint32_t trippedAtMs  = 0;
  bool     outputWasOn  = false; // был ли выход включён в момент срабатывания
};

static DeadmanCtx dm;

/** Отметка «главный ответил». Вызывается ТОЛЬКО при успешном ACK. */
static void dmFeed(uint32_t nowMs) {
  dm.lastSeenMs = nowMs;
  // Из TRIPPED в OK автоматически НЕ возвращаемся: см. шапку.
  if (dm.state == DM_OK || dm.state == DM_WARN) dm.state = DM_OK;
}

/**
 * Оценка состояния. Чистая функция — проверяется хостовыми тестами,
 * потому что цена ошибки здесь выше, чем в любом другом месте прошивки.
 *
 * outputOn — включён ли сейчас выход БП.
 * Возвращает true, если ТРЕБУЕТСЯ немедленно снять напряжение.
 */
static bool dmEvaluate(uint32_t nowMs, bool outputOn) {
  // Стартовое состояние: главного ещё не видели. Пока выход выключен,
  // это не авария — узел мог загрузиться первым.
  if (dm.lastSeenMs == 0) {
    if (!outputOn) return false;
    // Но если выход УЖЕ под током, а главного не было ни разу — снимаем.
    // Такое бывает после перезагрузки узла при работающем БП.
    dm.state = DM_TRIPPED;
    dm.outputWasOn = true;
    dm.tripCount++;
    dm.trippedAtMs = nowMs;
    return true;
  }

  uint32_t silence = nowMs - dm.lastSeenMs;

  if (dm.state == DM_TRIPPED || dm.state == DM_LOCKED) return false; // уже сняли

  if (silence >= PSU_DEADMAN_MS) {
    dm.state = DM_TRIPPED;
    dm.outputWasOn = outputOn;
    dm.tripCount++;
    dm.trippedAtMs = nowMs;
    // Возвращаем true, даже если выход был выключен: команда OUTP OFF
    // безвредна, а состояние БП мы знаем лишь по последнему опросу.
    return true;
  }
  if (silence >= PSU_DEADMAN_WARN_MS) { dm.state = DM_WARN; return false; }
  return false;
}

/** Перевод в LOCKED после того, как напряжение фактически снято. */
static void dmConfirmTripped() {
  if (dm.state == DM_TRIPPED) dm.state = DM_LOCKED;
}

/** Разрешено ли включать выход БП.
 *  После срабатывания — нет, пока оператор явно не снимет блокировку. */
static bool dmOutputAllowed() {
  return dm.state == DM_OK || dm.state == DM_WARN;
}

/** Явное снятие блокировки оператором. */
static void dmRelease() {
  if (dm.state == DM_LOCKED || dm.state == DM_TRIPPED) dm.state = DM_OK;
}

/** Сколько миллисекунд осталось до срабатывания; 0 если уже сработал. */
static uint32_t dmMsToTrip(uint32_t nowMs) {
  if (dm.state == DM_TRIPPED || dm.state == DM_LOCKED) return 0;
  if (dm.lastSeenMs == 0) return PSU_DEADMAN_MS;
  uint32_t silence = nowMs - dm.lastSeenMs;
  return (silence >= PSU_DEADMAN_MS) ? 0 : (PSU_DEADMAN_MS - silence);
}

static void dmReset() { dm = DeadmanCtx(); }

#ifdef ARDUINO
static String dmStatusJson(uint32_t nowMs) {
  char b[192];
  snprintf(b, sizeof(b),
    "{\"state\":\"%s\",\"silence_ms\":%lu,\"to_trip_ms\":%lu,"
    "\"trips\":%lu,\"output_allowed\":%s}",
    DM_STATE_NAME[dm.state],
    (unsigned long)(dm.lastSeenMs ? nowMs - dm.lastSeenMs : 0),
    (unsigned long)dmMsToTrip(nowMs),
    (unsigned long)dm.tripCount,
    dmOutputAllowed() ? "true" : "false");
  return String(b);
}
#endif
