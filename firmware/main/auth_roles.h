// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// auth_roles.h — РОЛЕВОЕ РАЗГРАНИЧЕНИЕ ДОСТУПА (REQ-07)
// Electrolyzer Na2SO4 · главный контроллер build3.main 1.0x
// ----------------------------------------------------------------------------
// ЗАКРЫВАЕТ: РЭ §1.2 заявляет три роли (Администратор / Оператор /
// Наблюдатель), в прошивке главного контроллера аутентификации НЕТ ВООБЩЕ
// (поиск token|auth|password даёт 0 совпадений). Следствие: любой в радиусе
// Wi-Fi может подать POST /api/psu/set_voltage или /api/experiment/start на
// установку под током, остановить чужой опыт или изменить калибровку.
//
// ГЛАВНЫЙ ПРИНЦИП БЕЗОПАСНОСТИ, ЗАЛОЖЕННЫЙ ЗДЕСЬ
//   *** АВАРИЙНЫЙ СТОП НИКОГДА НЕ ТРЕБУЕТ АВТОРИЗАЦИИ. ***
//   Останов опасного процесса должен быть доступен ЛЮБОМУ, кто видит аварию,
//   без пароля, роли и сети. Требовать токен для E-STOP — грубая ошибка
//   проектирования: в аварийной ситуации оператор может не помнить пароль,
//   а посторонний свидетель его заведомо не знает. Разрешительные действия
//   (подать напряжение, запустить опыт) — под защитой; запретительные
//   (снять напряжение, остановить) — открыты всегда.
//   Программный E-STOP при этом НЕ заменяет физический выключатель.
//
// МОДЕЛЬ РОЛЕЙ
//   VIEWER   — только чтение телеметрии и журналов (роль по умолчанию,
//              без токена). Соответствует «Наблюдателю» из РЭ.
//   OPERATOR — ведение опыта: старт/пауза/стоп, уставки БП в пределах лимитов.
//   ADMIN    — всё вышеперечисленное + калибровки, лимиты, настройки сети,
//              сброс моделей и счётчиков.
//   NODE     — машинный доступ для измерительного узла (только POST телеметрии).
//              В Build 6 узел один и передаёт также состояние БП, но прав
//              на УПРАВЛЕНИЕ питанием у него нет: он их исполняет, а не выдаёт.
//              Отдельный токен: узел не человек, ему не нужны права оператора,
//              а компрометация его токена не должна давать управление БП.
//
// ХРАНЕНИЕ
//   Токены в NVS, при первом старте генерируются СЛУЧАЙНО и печатаются в
//   Serial один раз. Дефолтных паролей нет принципиально: в прошивке узла
//   admin/admin1234 захардкожен и ещё и подставлен в HTML-форму как value —
//   здесь эта ошибка не повторяется.
// ============================================================================
#pragma once

// BUILD5.01: версия заголовка. Скетч проверяет её на совпадение и выдаёт
// понятную ошибку, если рядом лежит файл от другой сборки. Без этой проверки
// рассогласование проявлялось как загадочное "X was not declared in this scope".
#define AUTH_ROLES_H_VERSION 600

// *** ВНЕШНИЕ ЗАВИСИМОСТИ, ОБЪЯВЛЕННЫЕ ЯВНО ***
// Модуль писался в контексте Build 5, где эти имена существовали глобально.
// При сборке отдельного скетча компилятор их не нашёл — две разные ошибки:
//
//   1) logf(...) конфликтовал с математической logf(float) из <math.h>:
//      'cannot convert const char* to float'. Переименовано в authLog.
//
//   2) httpServer — объект веб-сервера, живущий в скетче. Модуль не может
//      его создать (не знает имени и порта), но обязан к нему обращаться.
//      Решение: объявление extern. Скетч определяет объект сам, а если
//      использует другое имя — задаёт AUTH_HTTP_SERVER_DECL пустым и
//      подставляет ссылку сам.
extern WebServer httpServer;

// Вывод диагностики модуля. Отдельная функция, а не Serial.printf напрямую:
// при работе без консоли её можно заглушить одним местом.
static void authLog(const char* fmt, ...) {
  char b[192];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  Serial.println(b);
}

#include <stdarg.h>
#include <stdint.h>
#include <string.h>

enum Role : uint8_t { ROLE_VIEWER = 0, ROLE_OPERATOR = 1, ROLE_ADMIN = 2, ROLE_NODE = 3 };

static const char* ROLE_NAME[4] = { "viewer", "operator", "admin", "node" };

// Права: чем выше значение, тем больше полномочий (кроме ROLE_NODE — особая).
enum Capability : uint8_t {
  CAP_READ = 0,        // чтение телеметрии/журналов
  CAP_ESTOP,           // аварийный стоп — БЕЗ авторизации (см. шапку)
  CAP_RUN_EXPERIMENT,  // старт/пауза/стоп опыта
  CAP_SET_PSU,         // уставки напряжения/тока
  CAP_CALIBRATE,       // калибровка каналов
  CAP_CONFIGURE,       // лимиты, сеть, сброс моделей/счётчиков
  CAP_POST_TELEMETRY,  // приём кадров от SensorNode
};

#pragma pack(push, 1)
struct AuthConfig {
  char operatorToken[33];
  char adminToken[33];
  char nodeToken[33];
  uint8_t initialised;
  uint8_t nodeProvisioned;   // BUILD5.01: 1 = оператор ввёл NODE-токен
  uint32_t crc;
};
#pragma pack(pop)

static AuthConfig authCfg;
static uint32_t authDenials = 0;      // счётчик отказов (диагностика/подбор)

/** Введён ли NODE-токен оператором (а не остался сгенерированным по умолчанию).
 *  Платформенно-независимо: вынесено из #ifdef ARDUINO, чтобы покрываться
 *  хостовыми тестами (та же ошибка ранее была с tokenEquals). */
static bool authNodeTokenProvisioned() { return authCfg.nodeProvisioned == 1; }

/** Режим приёма телеметрии узла — для /api/status: "token" | "open" */
static const char* authNodeModeStr() {
  return authCfg.nodeProvisioned ? "token" : "open";
}

// ---------------------------------------------------------------------------
// Матрица прав
// ---------------------------------------------------------------------------
// BUILD5.01: признак того, что NODE-токен реально введён оператором.
// Пока он не введён, телеметрия принимается БЕЗ токена (см. authRequire).
static bool authNodeTokenProvisioned();

static bool roleCan(Role r, Capability c) {
  // E-STOP разрешён ВСЕМ и ВСЕГДА. Это не упущение, а осознанное решение.
  if (c == CAP_ESTOP) return true;
  // Чтение открыто: установка стоит в изолированной лабораторной сети,
  // а сокрытие телеметрии не повышает безопасность процесса.
  if (c == CAP_READ) return true;

  switch (r) {
    case ROLE_NODE:
      // Машинная роль: ТОЛЬКО приём телеметрии. Никакого управления.
      return c == CAP_POST_TELEMETRY;
    case ROLE_ADMIN:
      return true;
    case ROLE_OPERATOR:
      return c == CAP_RUN_EXPERIMENT || c == CAP_SET_PSU;
    case ROLE_VIEWER:
    default:
      return false;
  }
}

/**
 * Сравнение токенов за ПОСТОЯННОЕ время — защита от тайминг-атаки.
 * Обычный strcmp прекращает сравнение на первом различии, и по времени
 * ответа можно посимвольно подобрать токен. Здесь обходятся все байты.
 * Платформенно-независимая функция: вынесена из #ifdef ARDUINO, чтобы
 * покрываться хостовыми тестами.
 */
static bool tokenEquals(const char* a, const char* b) {
  if (!a || !b) return false;
  size_t la = strlen(a), lb = strlen(b);
  if (la != lb || la == 0) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < la; i++) diff |= (uint8_t)(a[i] ^ b[i]);
  return diff == 0;
}

#ifdef ARDUINO
#include <Preferences.h>
#include <esp_random.h>

static Preferences prefsAuth;

/** CRC32 (IEEE 802.3). Своя копия, чтобы модуль не зависел от порядка
 *  включения заголовков: см. пояснение в authCrc(). */
static uint32_t authCrc32(const void* data, size_t len) {
  const uint8_t* p = (const uint8_t*)data;
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= p[i];
    for (uint8_t b = 0; b < 8; b++)
      crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
  }
  return ~crc;
}

static uint32_t authCrc(const AuthConfig& c) {
  // ИСПРАВЛЕНО ПРИ ПЕРВОЙ НАСТОЯЩЕЙ СБОРКЕ. Здесь вызывался calCrc32() из
  // calibration.h — «из calibration.h» стояло в комментарии, но самого
  // #include не было. В Build 5 порядок включения в .ino случайно давал
  // нужный результат; при другом порядке компилятор выдаёт
  //     'calCrc32' was not declared in this scope
  // Модуль не должен зависеть от порядка включения — CRC считается своей.
  return authCrc32(&c, sizeof(AuthConfig) - sizeof(uint32_t));
}

/** Генерация случайного токена (32 hex-символа = 128 бит энтропии) */
static void genToken(char* out, size_t len) {
  static const char* hex = "0123456789abcdef";
  for (size_t i = 0; i < len - 1; i++) out[i] = hex[esp_random() & 0x0F];
  out[len - 1] = 0;
}

static void authSave() {
  authCfg.crc = authCrc(authCfg);
  prefsAuth.begin("elxauth", false);
  prefsAuth.putBytes("cfg", &authCfg, sizeof(authCfg));
  prefsAuth.end();
}

static void authInit() {
  memset(&authCfg, 0, sizeof(authCfg));
  prefsAuth.begin("elxauth", true);
  size_t got = prefsAuth.getBytes("cfg", &authCfg, sizeof(authCfg));
  prefsAuth.end();

  bool valid = (got == sizeof(authCfg)) && authCfg.initialised == 1 &&
               authCfg.crc == authCrc(authCfg);

  if (!valid) {
    // Первый запуск: генерируем СЛУЧАЙНЫЕ токены. Дефолтных паролей нет.
    genToken(authCfg.operatorToken, sizeof(authCfg.operatorToken));
    genToken(authCfg.adminToken, sizeof(authCfg.adminToken));
    genToken(authCfg.nodeToken, sizeof(authCfg.nodeToken));
    authCfg.initialised = 1;
    authSave();
    Serial.println("========================================================");
    Serial.println("[AUTH] ПЕРВЫЙ ЗАПУСК — СГЕНЕРИРОВАНЫ ТОКЕНЫ.");
    Serial.println("       Запишите их: повторно показаны НЕ БУДУТ.");
    Serial.printf ("       ADMIN    : %s\n", authCfg.adminToken);
    Serial.printf ("       OPERATOR : %s\n", authCfg.operatorToken);
    Serial.printf ("       NODE     : %s\n", authCfg.nodeToken);
    Serial.println("  ТЕЛЕМЕТРИЯ УЗЛА пока принимается БЕЗ токена (режим open).");
    Serial.println("  Введите NODE-токен на узле, чтобы включить проверку.");
    Serial.println("========================================================");
  } else {
    Serial.printf("[AUTH] tokens loaded, node telemetry mode = %s\n", authNodeModeStr());
  }
}

/** Определение роли по предъявленному токену */
static Role authRoleOf(const String& token) {
  if (!token.length()) return ROLE_VIEWER;
  const char* t = token.c_str();
  if (tokenEquals(t, authCfg.adminToken))    return ROLE_ADMIN;
  if (tokenEquals(t, authCfg.operatorToken)) return ROLE_OPERATOR;
  if (tokenEquals(t, authCfg.nodeToken))     return ROLE_NODE;
  return ROLE_VIEWER;
}

/** Извлечение токена из запроса: заголовок X-Auth-Token или параметр token */
static Role authCurrentRole() {
  String tok = "";
  if (httpServer.hasHeader("X-Auth-Token")) tok = httpServer.header("X-Auth-Token");
  if (!tok.length() && httpServer.hasArg("token")) tok = httpServer.arg("token");
  return authRoleOf(tok);
}

/**
 * Гейт для эндпоинта. Возвращает true, если доступ разрешён.
 * При отказе САМ отправляет 403 — вызывающему остаётся только выйти.
 */
static bool authRequire(Capability cap) {
  Role r = authCurrentRole();
  if (roleCan(r, cap)) return true;

  // ---------------------------------------------------------------------
  // BUILD5.01 — ИСПРАВЛЕНИЕ РЕГРЕССИИ.
  // В build5.00 приём телеметрии был закрыт токеном, а прошивка узла его не
  // отправляла: узел получал 403 на каждый кадр и выглядел «не видит главный».
  // Стенд оказывался неработоспособен сразу после заливки.
  //
  // Решение — «безопасно по конфигурации, работоспособно по умолчанию»:
  // пока NODE-токен НЕ введён оператором, телеметрия принимается открыто,
  // но состояние видно в /api/status (node_auth) и пишется в лог.
  // Как только токен введён — проверка становится обязательной.
  //
  // Почему именно так: молчаливая блокировка данных опаснее открытого приёма
  // в изолированной лабораторной сети. Управление БП и опытом при этом
  // остаётся закрытым всегда.
  // ---------------------------------------------------------------------
  if (cap == CAP_POST_TELEMETRY && !authNodeTokenProvisioned()) {
    static uint32_t lastWarn = 0;
    if (millis() - lastWarn > 30000) {
      lastWarn = millis();
      authLog("[AUTH] telemetry accepted WITHOUT token (NODE token not provisioned)");
    }
    return true;
  }

  authDenials++;
  authLog("[AUTH] DENIED cap=%u role=%s (token %s)",
       (unsigned)cap, ROLE_NAME[r],
       httpServer.hasHeader("X-Auth-Token") ? "present-but-wrong" : "absent");
  httpServer.send(403, "application/json",
    "{\"ok\":false,\"error\":\"forbidden\",\"cap\":\"see /api/whoami\"}");
  return false;
}

/** Смена токена (только ADMIN). Факт смены — в фискальный журнал. */
static bool authSetToken(Role which, const String& newToken) {
  if (newToken.length() < 8 || newToken.length() > 32) return false;
  char* dst = which == ROLE_ADMIN    ? authCfg.adminToken
            : which == ROLE_OPERATOR ? authCfg.operatorToken
            : which == ROLE_NODE     ? authCfg.nodeToken : nullptr;
  if (!dst) return false;
  snprintf(dst, 33, "%s", newToken.c_str());
  if (which == ROLE_NODE) authCfg.nodeProvisioned = 1;   // BUILD5.01
  authSave();
  authLog("[AUTH] token changed for role=%s", ROLE_NAME[which]);
  return true;
}
#endif // ARDUINO

// ---------------------------------------------------------------------------
// ИНТЕГРАЦИЯ (в build3.main.1.00q3.ino)
//
//  1) #include "auth_roles.h"   — ПОСЛЕ calibration.h (нужен calCrc32)
//  2) в setup():  authInit();
//  3) собирать заголовок: httpServer.collectHeaders("X-Auth-Token");
//     (обязательно ДО httpServer.begin(), иначе заголовок не сохраняется)
//  4) обернуть эндпоинты:
//
//     // E-STOP — БЕЗ гейта, осознанно (см. шапку файла)
//     httpServer.on("/api/emergency_stop", HTTP_POST, [](){
//       httpReqCount++; queueCmd("OUTP OFF"); psuOutputEnabled=false;
//       httpServer.send(200,"application/json","{\"ok\":true}"); });
//
//     httpServer.on("/api/psu/set_voltage", HTTP_POST, [](){
//       if (!authRequire(CAP_SET_PSU)) return;
//       ... существующий код ... });
//
//     httpServer.on("/api/experiment/start", HTTP_POST, [](){
//       if (!authRequire(CAP_RUN_EXPERIMENT)) return;
//       ... });
//
//     httpServer.on("/api/sensor_node_update", HTTP_POST, [](){
//       if (!authRequire(CAP_POST_TELEMETRY)) return;
//       ... });
//
//     httpServer.on("/api/cal/two_point", HTTP_POST, [](){
//       if (!authRequire(CAP_CALIBRATE)) return;
//       ... });
//
//  5) в statusJson() добавить: jsonDoc["role"] = ROLE_NAME[authCurrentRole()];
//     — фронтенд по этому полю скрывает недоступные кнопки.
// ---------------------------------------------------------------------------
