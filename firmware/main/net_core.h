// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// net_core.h — СЕТЕВОЕ ЯДРО ГЛАВНОГО КОНТРОЛЛЕРА
// ----------------------------------------------------------------------------
// ТРЕБОВАНИЯ ТЗ: M-09, D-01, D-02, D-03.
//
// ГЛАВНОЕ ОТЛИЧИЕ ОТ BUILD 5: НИ ОДИН СЕТЕВОЙ ПАРАМЕТР НЕ ЗАВИСИТ
// ОТ ОБЪЁМА СВОБОДНОЙ ПАМЯТИ.
//
// Почему это вынесено в требование, а не оставлено на усмотрение реализации.
// В Build 5 режим точки доступа выбирался так:
//     apIsOpen = (intFree < 45000);
// Замеры в этой точке на одной и той же плате, четыре прогона подряд:
//     5.07 -> 44 788 (OPEN)   5.08 -> 47 416 (WPA2)
//     5.09 -> 44 804 (OPEN)   5.10 -> 44 708 (OPEN)
// Разброс 2 708 Б, порог 45 000 проходит ровно по его середине. Режим менялся
// САМ ОТ ЗАГРУЗКИ К ЗАГРУЗКЕ. Узел с сохранённым профилем WPA2 к открытой сети
// той же SSID не подключается — связи не было вовсе (sn=0, httpReq=0).
//
// Экономия от открытой сети составляла ~2 010 Б. Она не спасала USB Host
// (ему нужно 26 000 непрерывным блоком) и ни на что больше не влияла.
// Итог: два килобайта ценой недетерминированной и вдобавок незащищённой сети.
//
// ВЫВОД, ЗАЛОЖЕННЫЙ В BUILD 6: при нехватке ресурса система обязана
// ОТКАЗАТЬ ЯВНО, с причиной в логе и в статусе, а не тихо сменить режим
// работы. Тихая деградация превращает диагностику в гадание.
// ============================================================================
#pragma once

#define NET_CORE_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>

// --- неизменяемые параметры точки доступа ---
// WPA2 всегда. Открытый режим не предусмотрен конструкцией: см. шапку.
#define AP_SSID_DEFAULT   "Electrolyzer_AP"
#define AP_PASS_DEFAULT   "12345678"
#define AP_CHANNEL        6
#define AP_MAX_CLIENTS    4
#define BEACON_PORT       45454
#define BEACON_PERIOD_MS  3000

// Минимум памяти для подъёма STA поверх AP. Замер: STA занимает ~12 КБ,
// плюс запас на HTTP-сессии. В отличие от Build 5 порог НЕ выбирает режим —
// он только разрешает или запрещает дополнительную функцию, и отказ виден.
#define STA_MIN_INT_RAM   40000u

enum NetMode : uint8_t { NET_AP_ONLY = 0, NET_AP_STA = 1 };

struct NetConfig {
  char ssidAp[33]   = AP_SSID_DEFAULT;
  char passAp[65]   = AP_PASS_DEFAULT;
  char ssidSta[33]  = "";
  char passSta[65]  = "";
  char hostname[24] = "electrolyzer";
  bool staEnabled   = false;
};

struct NetState {
  NetMode  mode        = NET_AP_ONLY;
  bool     staLinked   = false;
  uint32_t staAttempts = 0;
  char     skipReason[48] = "";   // почему STA не поднят (D-03)
  uint32_t beaconsSent = 0;
};

static NetConfig netCfg;
static NetState  netState;

/**
 * Можно ли поднимать STA при текущей памяти.
 * Вынесено отдельной функцией: решение проверяется хостовыми тестами,
 * а не наблюдается постфактум по поведению платы.
 *
 * ВАЖНО: результат влияет ТОЛЬКО на наличие STA. Режим точки доступа,
 * шифрование, канал и SSID остаются неизменными при любом исходе (D-01).
 */
static bool netCanStartSta(bool staEnabled, size_t ssidLen,
                           size_t intFree, char* why, size_t whyLen) {
  auto no = [&](const char* m) { if (why && whyLen) snprintf(why, whyLen, "%s", m); return false; };
  if (why && whyLen) why[0] = 0;
  if (!staEnabled)            return no("STA disabled in config");
  if (ssidLen == 0)           return no("STA SSID not set");
  if (intFree < STA_MIN_INT_RAM) {
    char b[48];
    snprintf(b, sizeof(b), "low INT RAM %u < %u", (unsigned)intFree, (unsigned)STA_MIN_INT_RAM);
    return no(b);
  }
  return true;
}

/** Параметры точки доступа. Возвращает false, если запрошено шифрование
 *  без пароля — такая конфигурация отвергается, а не «понижается» до OPEN. */
static bool netApParamsValid(const char* ssid, const char* pass, char* why, size_t whyLen) {
  if (why && whyLen) why[0] = 0;
  if (!ssid || strlen(ssid) == 0) {
    if (why && whyLen) snprintf(why, whyLen, "AP SSID empty");
    return false;
  }
  // WPA2 требует минимум 8 символов. Молча поднять открытую сеть нельзя:
  // это ровно та тихая деградация, из-за которой узел терял связь.
  if (!pass || strlen(pass) < 8) {
    if (why && whyLen) snprintf(why, whyLen, "AP password shorter than 8 chars (WPA2 required)");
    return false;
  }
  return true;
}

/** Строка режима для статуса и экрана. */
static const char* netModeStr() {
  if (netState.mode == NET_AP_ONLY) return "AP";
  return netState.staLinked ? "AP+STA" : "AP (STA connecting)";
}

#ifdef ARDUINO
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <esp_heap_caps.h>

static WiFiUDP  beaconUdp;
static uint32_t beaconLastMs = 0;

static void netLoad() {
  Preferences p;
  p.begin("elxnet", true);
  String s;
  s = p.getString("apSsid", AP_SSID_DEFAULT); snprintf(netCfg.ssidAp,  sizeof(netCfg.ssidAp),  "%s", s.c_str());
  s = p.getString("apPass", AP_PASS_DEFAULT); snprintf(netCfg.passAp,  sizeof(netCfg.passAp),  "%s", s.c_str());
  s = p.getString("stSsid", "");              snprintf(netCfg.ssidSta, sizeof(netCfg.ssidSta), "%s", s.c_str());
  s = p.getString("stPass", "");              snprintf(netCfg.passSta, sizeof(netCfg.passSta), "%s", s.c_str());
  s = p.getString("host", "electrolyzer");    snprintf(netCfg.hostname,sizeof(netCfg.hostname),"%s", s.c_str());
  netCfg.staEnabled = p.getBool("stEn", false);
  p.end();
}

static void netSave() {
  Preferences p;
  p.begin("elxnet", false);
  p.putString("apSsid", netCfg.ssidAp);
  p.putString("apPass", netCfg.passAp);
  p.putString("stSsid", netCfg.ssidSta);
  p.putString("stPass", netCfg.passSta);
  p.putString("host",   netCfg.hostname);
  p.putBool("stEn",     netCfg.staEnabled);
  p.end();
}

/**
 * Подъём сети. Точка доступа поднимается ВСЕГДА и всегда в WPA2.
 * STA — дополнительная функция; её отсутствие не меняет режим AP.
 */
static bool netBegin() {
  char why[64];
  if (!netApParamsValid(netCfg.ssidAp, netCfg.passAp, why, sizeof(why))) {
    // Возврат к заводским параметрам вместо открытой сети: прибор обязан
    // остаться доступным, но не ценой отсутствия шифрования.
    Serial.printf("[NET] конфигурация AP отвергнута (%s) -> заводские параметры\n", why);
    snprintf(netCfg.ssidAp, sizeof(netCfg.ssidAp), "%s", AP_SSID_DEFAULT);
    snprintf(netCfg.passAp, sizeof(netCfg.passAp), "%s", AP_PASS_DEFAULT);
  }

  size_t intFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  bool wantSta = netCanStartSta(netCfg.staEnabled, strlen(netCfg.ssidSta),
                                intFree, netState.skipReason, sizeof(netState.skipReason));

  WiFi.mode(wantSta ? WIFI_AP_STA : WIFI_AP);
  WiFi.setSleep(false);
  bool apOk = WiFi.softAP(netCfg.ssidAp, netCfg.passAp, AP_CHANNEL, false, AP_MAX_CLIENTS);
  netState.mode = wantSta ? NET_AP_STA : NET_AP_ONLY;

  Serial.printf("[NET] AP WPA2 '%s' %s IP=%s (INT=%u)\n",
                netCfg.ssidAp, apOk ? "OK" : "ОШИБКА",
                WiFi.softAPIP().toString().c_str(), (unsigned)intFree);

  if (wantSta) {
    WiFi.setHostname(netCfg.hostname);
    WiFi.begin(netCfg.ssidSta, netCfg.passSta);
    netState.staAttempts++;
    Serial.printf("[NET] STA -> '%s'\n", netCfg.ssidSta);
  } else if (netCfg.staEnabled) {
    // D-03: причина отказа видна и в логе, и в статусе — не тихо.
    Serial.printf("[NET] STA НЕ ПОДНЯТ: %s\n", netState.skipReason);
  }

  if (MDNS.begin(netCfg.hostname)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("[NET] mDNS: http://%s.local\n", netCfg.hostname);
  }
  beaconUdp.begin(BEACON_PORT);
  return apOk;
}

/** Неблокирующее обслуживание STA. */
static void netPoll() {
  bool linked = (WiFi.status() == WL_CONNECTED);
  if (linked != netState.staLinked) {
    netState.staLinked = linked;
    if (linked) Serial.printf("[NET] STA подключён: %s RSSI=%d\n",
                              WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
    else        Serial.println("[NET] STA отключён");
  }
}

/** UDP-маяк: узлы и фронтенд находят прибор без mDNS. */
static void netBeaconTick(const char* fwStamp) {
  if (millis() - beaconLastMs < BEACON_PERIOD_MS) return;
  beaconLastMs = millis();

  char msg[224];
  snprintf(msg, sizeof(msg),
    "{\"dev\":\"electrolyzer-main\",\"stamp\":\"%s\",\"host\":\"%s\","
    "\"ap_ip\":\"%s\",\"sta_ip\":\"%s\",\"sta\":%s,\"port\":80,\"ws\":81}",
    fwStamp, netCfg.hostname,
    WiFi.softAPIP().toString().c_str(),
    netState.staLinked ? WiFi.localIP().toString().c_str() : "",
    netState.staLinked ? "true" : "false");

  beaconUdp.beginPacket(IPAddress(255,255,255,255), BEACON_PORT);
  beaconUdp.write((const uint8_t*)msg, strlen(msg));
  beaconUdp.endPacket();

  if (netState.staLinked) {
    IPAddress bc = WiFi.localIP(), sn = WiFi.subnetMask();
    for (int i = 0; i < 4; i++) bc[i] = (bc[i] & sn[i]) | (~sn[i] & 0xFF);
    beaconUdp.beginPacket(bc, BEACON_PORT);
    beaconUdp.write((const uint8_t*)msg, strlen(msg));
    beaconUdp.endPacket();
  }
  netState.beaconsSent++;
}

static String netStatusJson() {
  char b[288];
  snprintf(b, sizeof(b),
    "{\"mode\":\"%s\",\"ap_ssid\":\"%s\",\"ap_ip\":\"%s\",\"encryption\":\"WPA2\","
    "\"sta_enabled\":%s,\"sta_linked\":%s,\"sta_ip\":\"%s\",\"sta_rssi\":%d,"
    "\"skip_reason\":\"%s\",\"mdns\":\"%s.local\",\"beacons\":%lu}",
    netModeStr(), netCfg.ssidAp, WiFi.softAPIP().toString().c_str(),
    netCfg.staEnabled ? "true" : "false",
    netState.staLinked ? "true" : "false",
    netState.staLinked ? WiFi.localIP().toString().c_str() : "",
    netState.staLinked ? (int)WiFi.RSSI() : 0,
    netState.skipReason, netCfg.hostname,
    (unsigned long)netState.beaconsSent);
  return String(b);
}
#endif // ARDUINO
