// [build6.00] Electrolyzer Na2SO4 — Build 6 / объединённый узел
// ============================================================================
// psu_usb.h — ТРАНСПОРТ USB CDC ДЛЯ БЛОКА ПИТАНИЯ (EspUsbHost)
// ----------------------------------------------------------------------------
// ТРЕБОВАНИЕ ТЗ: P-01.
//
// РАЗДЕЛЕНИЕ ОТВЕТСТВЕННОСТИ
//   psu_scpi.h — ЧТО говорить прибору и как понимать ответ. Чистые функции,
//                покрыты 50 хостовыми проверками, железа не касаются.
//   psu_usb.h  — КАК доставить байты. Работа с USB-стеком, тестируется
//                только на плате.
//   Такое деление сделано намеренно: в Build 5 разбор ответа был вплетён
//   в обработчик приёма, и любая правка формата требовала выезда к стенду.
//
// ЧТО ПЕРЕНЕСЕНО ИЗ BUILD 5 БЕЗ ИЗМЕНЕНИЙ (проверено на реальном OWON SPE)
//   * последовательность подключения: setAddress -> begin(115200) ->
//     setBaudRate -> setDtr(true) -> setRts(true) -> пауза 600 мс;
//     без DTR/RTS прибор не отвечает, без паузы теряется первый запрос;
//   * приём построчно с отбрасыванием '\r';
//   * отправка команды с завершением "\r\n".
//
// ЧЕМ ОТЛИЧАЕТСЯ ОТ BUILD 5
//
// 1) НЕТ ВЫЗОВА forceUsbModeOnce().
//    В Build 5 требовалось перевести EXIO5 расширителя CH422G в LOW — это
//    особенность платы Waveshare ESP32-S3 Touch LCD 7B. На SparkleION
//    расширителя нет, USB-OTG разведён штатно. Вызов сюда НЕ переносится:
//    он обращался бы к несуществующему устройству на I2C.
//
// 2) *** ПРИНУДИТЕЛЬНОЕ OUTP OFF ПРИ ПОДКЛЮЧЕНИИ — ОБЯЗАТЕЛЬНО. ***
//    При старте узла состояние выхода БП неизвестно: прибор мог остаться
//    под током после аварийной перезагрузки. Подхватывать неизвестное
//    состояние нельзя — сначала снимаем напряжение, потом спрашиваем.
//    Это дублирует deadman, но на другом уровне: deadman реагирует на
//    потерю связи, а здесь закрывается момент до её установления.
//
// 3) ТАЙМАУТ ОЖИДАНИЯ ОТВЕТА.
//    Без него зависший запрос заблокировал бы очередь навсегда: узел
//    перестал бы опрашивать БП, но продолжал слать телеметрию с последними
//    значениями — оператор не увидел бы разницы.
// ============================================================================
#pragma once

#define PSU_USB_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>

// Скорость CDC. У OWON SPE фиксирована.
#define PSU_BAUD 115200
// Пауза после установления CDC: прибор не готов принимать сразу.
#define PSU_CONNECT_SETTLE_MS 600
// Таймаут ответа. Больше 2 с не ждём: при 1 Гц телеметрии это уже два кадра.
#define PSU_REPLY_TIMEOUT_MS 2000
// Безопасность: снимать напряжение при обнаружении прибора.
#define PSU_FORCE_OUTPUT_OFF_ON_CONNECT true

// --- состояние транспорта ---
static bool     puConnected   = false;   // устройство обнаружено
static bool     puCdcReady    = false;   // CDC открыт, можно слать
static bool     puIdnSeen     = false;   // прибор представился
static uint16_t puVid = 0, puPid = 0;
static char     puIdn[80]     = "";
static uint32_t puTxCount = 0, puRxLines = 0, puTimeouts = 0;

// Ожидание ответа
static bool     puAwaiting    = false;
static char     puActiveCmd[40] = "";
static uint32_t puSentMs      = 0;

/** Истёк ли таймаут ответа. Вынесено функцией — проверяется на хосте. */
static bool puReplyTimedOut(uint32_t nowMs) {
  return puAwaiting && (nowMs - puSentMs) > PSU_REPLY_TIMEOUT_MS;
}

/** Готов ли транспорт принять команду. */
static bool puCanSend() { return puCdcReady && !puAwaiting; }

#ifdef ARDUINO
#include <EspUsbHost.h>

static EspUsbHost           psuHost;
static EspUsbHostCdcSerial  psuCdc(psuHost);

// Очередь исходящих команд заполняется из cmd_exec (ядро 0),
// а разбирается здесь (ядро 1) — см. требование N-01.
extern QueueHandle_t qPsuCmd;

/** Обратный вызов на принятую строку. Задаётся скетчем: сюда приходит
 *  готовая строка ответа, а разбор делает psu_scpi.h. */
static void (*puOnLine)(const char* line, const char* forCmd) = nullptr;

/** Отправка команды. Возвращает false, если транспорт занят или не готов. */
static bool puSend(const char* cmd) {
  if (!cmd || !*cmd) return false;
  if (!puCdcReady || !psuCdc.connected()) return false;
  if (puAwaiting) return false;                 // предыдущий ответ не получен

  psuCdc.print(cmd);
  psuCdc.print("\r\n");
  puTxCount++;

  // Ответа ждём только на команды с '?'. Уставки его не возвращают,
  // и ожидание заблокировало бы очередь на весь таймаут.
  if (psuExpectsResponse(cmd)) {
    snprintf(puActiveCmd, sizeof(puActiveCmd), "%s", cmd);
    puAwaiting = true;
    puSentMs = millis();
  } else {
    puActiveCmd[0] = 0;
    puAwaiting = false;
  }
  return true;
}

/** Чтение принятых байт и сборка строк. Неблокирующее. */
static void puPollRx() {
  static char buf[256];
  static size_t len = 0;

  while (psuCdc.available()) {
    char c = (char)psuCdc.read();
    if (c == '\r') continue;
    if (c == '\n') {
      buf[len] = 0;
      if (len) {
        puRxLines++;
        // Опознание прибора: ответ на *IDN? может прийти и незапрошенным.
        if (psuIsIdnLine(buf)) {
          puIdnSeen = true;
          snprintf(puIdn, sizeof(puIdn), "%s", buf);
        }
        if (puOnLine) puOnLine(buf, puActiveCmd);
        puAwaiting = false;
        puActiveCmd[0] = 0;
      }
      len = 0;
    } else if (len < sizeof(buf) - 1) {
      buf[len++] = c;
    }
  }

  // Ответ не пришёл — освобождаем очередь. Иначе один зависший запрос
  // остановил бы опрос БП навсегда, а телеметрия продолжала бы идти
  // с последними значениями: оператор не заметил бы разницы.
  if (puReplyTimedOut(millis())) {
    puTimeouts++;
    Serial.printf("[PSU] таймаут ответа на '%s'\n", puActiveCmd);
    puAwaiting = false;
    puActiveCmd[0] = 0;
  }
}

/** Инициализация USB Host. Вызывать один раз в setup(). */
static bool puBegin() {
  psuHost.onDeviceConnected([](const EspUsbHostDeviceInfo& dev) {
    puConnected = true;
    puIdnSeen = false;
    puVid = dev.vid; puPid = dev.pid;
    Serial.printf("[PSU] USB подключён VID=%04X PID=%04X %s\n",
                  dev.vid, dev.pid, dev.product ? dev.product : "");

    psuCdc.setAddress(dev.address);
    if (!psuCdc.begin(PSU_BAUD)) {
      Serial.println("[PSU] CDC не открылся — прибор не поддерживает CDC?");
      return;
    }
    // Порядок и наличие DTR/RTS обязательны: без них OWON SPE молчит.
    psuCdc.setBaudRate(PSU_BAUD);
    psuCdc.setDtr(true);
    psuCdc.setRts(true);
    delay(PSU_CONNECT_SETTLE_MS);      // без паузы теряется первый запрос
    puCdcReady = true;
    puAwaiting = false;
    Serial.printf("[PSU] CDC готов, %d бод\n", PSU_BAUD);

    // *** БЕЗОПАСНОСТЬ: состояние выхода при старте НЕИЗВЕСТНО. ***
    // Прибор мог остаться под током после аварийной перезагрузки узла.
    // Снимаем напряжение ДО опроса, а не после.
    if (PSU_FORCE_OUTPUT_OFF_ON_CONNECT) {
      psuCdc.print("OUTP OFF\r\n");
      Serial.println("[PSU] БЕЗОПАСНОСТЬ: выход принудительно выключен");
    }
    // Опрос состояния — через общую очередь, чтобы не обходить дисциплину
    // «одна команда за раз».
    PsuCmdMsg m;
    snprintf(m.scpi, sizeof(m.scpi), "*IDN?");   xQueueSend(qPsuCmd, &m, 0);
    snprintf(m.scpi, sizeof(m.scpi), "OUTP?");   xQueueSend(qPsuCmd, &m, 0);
    snprintf(m.scpi, sizeof(m.scpi), "VOLT?");   xQueueSend(qPsuCmd, &m, 0);
    snprintf(m.scpi, sizeof(m.scpi), "CURR?");   xQueueSend(qPsuCmd, &m, 0);
  });

  psuHost.onDeviceDisconnected([](const EspUsbHostDeviceInfo& dev) {
    (void)dev;
    Serial.println("[PSU] USB отключён");
    puConnected = puCdcReady = puIdnSeen = false;
    puAwaiting = false;
    psuCdc.end();
    psuCdc.clearAddress();
  });

  if (psuHost.begin()) {
    Serial.println("[PSU] USB Host запущен");
    return true;
  }
  Serial.printf("[PSU] USB Host НЕ ЗАПУЩЕН: %s\n", psuHost.lastErrorName());
  Serial.println("[PSU] Проверьте: Tools -> USB Mode = USB-OTG (TinyUSB)");
  return false;
}

/**
 * Обслуживание транспорта. Вызывать часто из задачи ядра 1.
 *
 * ИСПРАВЛЕНО ПРИ ПЕРВОЙ НАСТОЯЩЕЙ СБОРКЕ. Здесь стоял вызов psuHost.task().
 * В версии EspUsbHost, под которую писался код, стек требовал ручной
 * прокрутки из loop(). В текущей версии библиотеки такого метода нет вовсе:
 * обслуживание вынесено во внутреннюю задачу FreeRTOS, а приём приходит
 * колбэком onSerialData. Компилятор выдал
 *     'class EspUsbHost' has no member named 'task'
 *
 * Эмулятор compile_check.py эту ошибку поймать НЕ МОГ: он подставляет
 * пустые заглушки внешних библиотек, и любой вызов несуществующего метода
 * для него выглядит корректным. Расхождение с реальным API обнаруживается
 * только настоящим тулчейном — что и произошло.
 *
 * puPollRx() оставлен: он разбирает уже принятые колбэком строки.
 */
static void puTask() {
  puPollRx();
}

static String puStatusJson() {
  char b[224];
  snprintf(b, sizeof(b),
    "{\"connected\":%s,\"cdc\":%s,\"idn_seen\":%s,\"vid\":\"%04X\",\"pid\":\"%04X\","
    "\"idn\":\"%s\",\"tx\":%lu,\"rx\":%lu,\"timeouts\":%lu}",
    puConnected ? "true" : "false", puCdcReady ? "true" : "false",
    puIdnSeen ? "true" : "false", puVid, puPid, puIdn,
    (unsigned long)puTxCount, (unsigned long)puRxLines,
    (unsigned long)puTimeouts);
  return String(b);
}
#endif // ARDUINO
