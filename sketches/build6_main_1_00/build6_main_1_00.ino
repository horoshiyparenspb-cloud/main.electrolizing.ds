// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// ГЛАВНЫЙ КОНТРОЛЛЕР: приём телеметрии, журнал, отчёты, веб-интерфейс
// Плата: ESP32-S3 (Waveshare Touch LCD 7B либо любая S3 с 16 МБ flash)
// ----------------------------------------------------------------------------
// НАСТРОЙКИ ARDUINO IDE:
//   Board            : ESP32S3 Dev Module
//   PSRAM            : OPI PSRAM
//   Flash Size       : 16MB
//   USB Mode         : Hardware CDC and JTAG
//   Partition Scheme : 16M Flash (3MB APP/9.9MB FATFS)
//   Upload Speed     : 921600
//
// *** ПОЧЕМУ ВЕБ-ИНТЕРФЕЙС, А НЕ LVGL НА ЭКРАНЕ ***
// Именно графическая подсистема съела память в Build 5: панель + LVGL заняли
// 43 892 Б, и USB Host перестал помещаться. Здесь экран не поднимается вовсе:
// весь ввод-вывод идёт через браузер по Wi-Fi. Следствия:
//   * памяти хватает с запасом, и это проверяется при сборке;
//   * ввод данных титрования возможен с телефона прямо у стенда;
//   * тот же интерфейс работает удалённо, из лаборатории.
// Экран можно добавить позже как индикатор состояния — но не как единственный
// способ ввода, иначе повторится история Build 5.
//
// *** ЧТО ЭТОТ УЗЕЛ ДЕЛАЕТ ***
//   1) поднимает точку доступа и веб-сервер;
//   2) принимает телеметрию от измерительного узла (POST /api/telemetry);
//   3) ведёт архив опытов и фискальный журнал;
//   4) принимает данные титрования — в том числе задним числом;
//   5) выдаёт отчёт ТОЛЬКО после ввода титрования исходного и конечного.
// ============================================================================

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ESPmDNS.h>
#include <WiFiUdp.h>
#include <esp_heap_caps.h>
#include <esp_random.h>

#define FW_VERSION   "build6.00-main"
#define FW_STAMP     "20260818-1700-main100"
#define PROJECT_NAME "Electrolyzer Na2SO4"

// Порядок включения важен: модули опираются друг на друга снизу вверх.
#include "mem_guard.h"
#include "net_core.h"
#include "rtc_time.h"
#include "fiscal_log.h"
#include "auth_roles.h"
#include "calibration.h"
#include "afe_registry.h"
#include "experiment_gate.h"
#include "process_safety.h"
#include "node_link.h"
#include "sample_balance.h"
#include "run_lifecycle.h"
#include "run_archive.h"
#include "diagnostics.h"
#include "diag_sequence.h"

// Не static: auth_roles.h объявляет его extern (см. пояснение в модуле).
WebServer httpServer(80);
static uint32_t  bootMs = 0;
static uint32_t  nextRunId = 1;

// Последняя телеметрия от узла — для отображения и сверки с титрованием.
struct LastTelemetry {
  float phCathOut = NAN, phAnodeOut = NAN;
  float ecCath = NAN, ecAnode = NAN;
  float tempCath = NAN, tempAnode = NAN;
  float psuVolt = NAN, psuCurr = NAN;
  uint32_t rxCount = 0;
  uint32_t lastMs = 0;
};
static LastTelemetry tlm;

// ---------------------------------------------------------------------------
// ВСПОМОГАТЕЛЬНОЕ
// ---------------------------------------------------------------------------
static String jsonEscape(const String& s) {
  String o; o.reserve(s.length() + 8);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if (c == '\n') o += "\\n";
    else o += c;
  }
  return o;
}

/** Извлечение числа из простого JSON без парсера.
 *  Полноценный парсер здесь избыточен: формат телеметрии наш собственный
 *  и фиксирован, а ArduinoJson добавил бы к образу десятки килобайт. */
static float jsonNum(const String& body, const char* key, float def) {
  String pat = String("\"") + key + "\":";
  int i = body.indexOf(pat);
  if (i < 0) return def;
  i += pat.length();
  while (i < (int)body.length() && (body[i] == ' ' || body[i] == '\t')) i++;
  int j = i;
  while (j < (int)body.length() &&
         (isdigit((unsigned char)body[j]) || body[j]=='-' || body[j]=='+' ||
          body[j]=='.' || body[j]=='e' || body[j]=='E')) j++;
  if (j == i) return def;
  return body.substring(i, j).toFloat();
}

static uint32_t jsonUint(const String& body, const char* key, uint32_t def) {
  float v = jsonNum(body, key, (float)def);
  return (v < 0) ? def : (uint32_t)v;
}

// ---------------------------------------------------------------------------
// ВЕБ-ИНТЕРФЕЙС
// Страница отдаётся одним куском из PROGMEM: без внешних файлов, CDN и
// зависимостей. Это принципиально — стенд работает в изолированной сети.
// ---------------------------------------------------------------------------
static const char PAGE_INDEX[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="ru"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Electrolyzer Na2SO4</title>
<style>
body{font-family:system-ui,sans-serif;margin:0;background:#0f1419;color:#e6e6e6}
header{background:#1a2332;padding:12px 16px;border-bottom:2px solid #2d4059}
h1{margin:0;font-size:18px}
.sub{font-size:12px;color:#8b9bb4;margin-top:4px}
main{padding:16px;max-width:900px}
.card{background:#1a2332;border:1px solid #2d4059;border-radius:6px;padding:14px;margin-bottom:14px}
.card h2{margin:0 0 10px;font-size:15px;color:#7eb3ff}
table{width:100%;border-collapse:collapse;font-size:14px}
td,th{padding:6px 8px;text-align:left;border-bottom:1px solid #263449}
th{color:#8b9bb4;font-weight:normal;font-size:12px}
.v{font-family:ui-monospace,monospace;font-size:15px}
.nan{color:#5a6b82}
label{display:block;margin:8px 0 3px;font-size:12px;color:#8b9bb4}
input,select{width:100%;padding:7px;background:#0f1419;border:1px solid #2d4059;
  border-radius:4px;color:#e6e6e6;font-size:14px;box-sizing:border-box}
button{background:#2d4059;color:#e6e6e6;border:none;padding:9px 16px;border-radius:4px;
  font-size:14px;cursor:pointer;margin-top:10px}
button:hover{background:#3d5a80}
button.warn{background:#7a3b3b}
pre{background:#0f1419;padding:12px;border-radius:4px;overflow-x:auto;font-size:12px;
  white-space:pre-wrap;border:1px solid #263449}
.wait{color:#e8b04b}.ok{color:#5fd68a}.err{color:#ff7b7b}
.g{display:grid;grid-template-columns:1fr 1fr;gap:10px}
@media(max-width:600px){.g{grid-template-columns:1fr}}
</style></head><body>
<header><h1>Electrolyzer Na<sub>2</sub>SO<sub>4</sub></h1>
<div class="sub" id="hdr">загрузка…</div></header>
<main>

<div class="card"><h2>Показания</h2>
<table id="tlm"><tr><td class="nan">нет данных от узла</td></tr></table></div>

<div class="card"><h2>Опыт</h2>
<div id="runstate">—</div>
<button onclick="api('/api/run/start','')">Начать опыт</button>
<button onclick="api('/api/run/finish','')">Завершить</button>
</div>

<div class="card"><h2>Ввод данных титрования</h2>
<div class="sub">Можно вносить задним числом: опыт ждёт данных сколько угодно.</div>
<div class="g">
<div><label>Номер опыта</label><input id="t_run" type="number" value="1"></div>
<div><label>Момент от начала, с (0 = исходный)</label><input id="t_sec" type="number" value="0"></div>
<div><label>Концентрация, моль/л</label><input id="t_c" type="number" step="0.0001" value="0.5"></div>
<div><label>Аликвота, мл</label><input id="t_al" type="number" step="0.1" value="5"></div>
</div>
<button onclick="titr()">Внести</button>
</div>

<div class="card"><h2>Архив опытов</h2>
<table id="arc"><tr><td class="nan">пусто</td></tr></table>
<label>Отчёт по опыту №</label>
<div class="g"><input id="r_run" type="number" value="1">
<button onclick="report()">Показать отчёт</button></div>
<pre id="rep" style="display:none"></pre>
</div>

<div class="card"><h2>Диагностика</h2>
<div id="diag">—</div>
<button onclick="api('/api/diag/start','')">Начать прогон</button>
<button onclick="api('/api/diag/confirm','')">Шаг выполнен</button>
</div>

<div class="card"><h2>Система</h2>
<table id="sys"></table></div>

</main><script>
function esc(s){return String(s).replace(/[&<>]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;'}[c]))}
function num(v,d){return (v===null||v===undefined||!isFinite(v))?'<span class=nan>—</span>'
  :'<span class=v>'+Number(v).toFixed(d)+'</span>'}
async function api(u,b){try{const r=await fetch(u,{method:'POST',body:b});
  const t=await r.text(); if(t) alert(t); tick();}catch(e){alert('ошибка: '+e)}}
async function titr(){
  const q=new URLSearchParams({run:t_run.value,sec:t_sec.value,c:t_c.value,al:t_al.value});
  api('/api/titration?'+q,'');}
async function report(){
  const r=await fetch('/api/report?run='+r_run.value); const t=await r.text();
  rep.style.display='block'; rep.textContent=t;}
async function tick(){try{
  const s=await (await fetch('/api/state')).json();
  hdr.textContent=s.fw+' · '+s.stamp+' · свободно '+Math.round(s.heap/1024)+' КБ';
  tlm.innerHTML='<tr><th>величина</th><th>католит</th><th>анолит</th></tr>'+
    '<tr><td>pH</td><td>'+num(s.ph_c,3)+'</td><td>'+num(s.ph_a,3)+'</td></tr>'+
    '<tr><td>УЭП, мСм/см</td><td>'+num(s.ec_c,2)+'</td><td>'+num(s.ec_a,2)+'</td></tr>'+
    '<tr><td>Температура, °C</td><td>'+num(s.t_c,1)+'</td><td>'+num(s.t_a,1)+'</td></tr>'+
    '<tr><td>БП</td><td colspan=2>'+num(s.psu_v,3)+' В · '+num(s.psu_i,3)+' А</td></tr>';
  runstate.innerHTML='Опыт <b>#'+s.run_id+'</b> — <span class="'+
    (s.phase_await?'wait':'ok')+'">'+esc(s.phase)+'</span>'+
    (s.report_why?'<div class=sub>'+esc(s.report_why)+'</div>':'');
  arc.innerHTML='<tr><th>опыт</th><th>состояние</th></tr>'+
    (s.archive.length?s.archive.map(a=>'<tr><td>'+esc(a.id)+'</td><td class="'+
      (a.ready?'ok':'wait')+'">'+esc(a.state)+'</td></tr>').join('')
    :'<tr><td class=nan colspan=2>пусто</td></tr>');
  diag.innerHTML=esc(s.diag);
  sys.innerHTML='<tr><td>Кадров от узла</td><td class=v>'+s.rx+'</td></tr>'+
    '<tr><td>Записей в журнале</td><td class=v>'+s.fiscal+'</td></tr>'+
    '<tr><td>Режим сети</td><td class=v>'+esc(s.net)+'</td></tr>'+
    '<tr><td>Аптайм, с</td><td class=v>'+s.up+'</td></tr>';
}catch(e){hdr.textContent='нет связи с контроллером'}}
tick();setInterval(tick,2000);
</script></body></html>)HTML";

// ---------------------------------------------------------------------------
// ОБРАБОТЧИКИ
// ---------------------------------------------------------------------------
static void hIndex() { httpServer.send_P(200, "text/html; charset=utf-8", PAGE_INDEX); }

static void hState() {
  char why[192] = "";
  uint8_t rep = rlReportAllowed(why, sizeof(why));

  String j = "{";
  j += "\"fw\":\"" FW_VERSION "\",\"stamp\":\"" FW_STAMP "\",";
  j += "\"heap\":" + String((unsigned long)ESP.getFreeHeap()) + ",";
  j += "\"up\":" + String((millis() - bootMs) / 1000) + ",";
  j += "\"rx\":" + String((unsigned long)tlm.rxCount) + ",";
  j += "\"fiscal\":" + String((unsigned long)fiscalSeq) + ",";
  j += "\"net\":\"" + String(netModeStr()) + "\",";
  j += "\"ph_c\":" + String(isfinite(tlm.phCathOut) ? String(tlm.phCathOut, 3) : "null") + ",";
  j += "\"ph_a\":" + String(isfinite(tlm.phAnodeOut) ? String(tlm.phAnodeOut, 3) : "null") + ",";
  j += "\"ec_c\":" + String(isfinite(tlm.ecCath) ? String(tlm.ecCath, 2) : "null") + ",";
  j += "\"ec_a\":" + String(isfinite(tlm.ecAnode) ? String(tlm.ecAnode, 2) : "null") + ",";
  j += "\"t_c\":" + String(isfinite(tlm.tempCath) ? String(tlm.tempCath, 1) : "null") + ",";
  j += "\"t_a\":" + String(isfinite(tlm.tempAnode) ? String(tlm.tempAnode, 1) : "null") + ",";
  j += "\"psu_v\":" + String(isfinite(tlm.psuVolt) ? String(tlm.psuVolt, 3) : "null") + ",";
  j += "\"psu_i\":" + String(isfinite(tlm.psuCurr) ? String(tlm.psuCurr, 3) : "null") + ",";
  j += "\"run_id\":" + String((unsigned long)run.runId) + ",";
  j += "\"phase\":\"" + String(RUN_PHASE_NAME[run.phase]) + "\",";
  j += "\"phase_await\":" + String(run.phase == RUN_AWAIT_TITRATION ? "true" : "false") + ",";
  j += "\"report_why\":\"" + jsonEscape(String(why)) + "\",";

  char dtxt[200]; dsStatusText(dtxt, sizeof(dtxt));
  j += "\"diag\":\"" + jsonEscape(String(dtxt)) + "\",";

  j += "\"archive\":[";
  bool first = true;
  for (uint8_t i = 0; i < RA_MAX_RUNS; i++) {
    if (!arc.run[i].valid) continue;
    char item[96]; raFormatListItem(i, item, sizeof(item));
    bool ready = arc.run[i].hasInitial && arc.run[i].hasFinal;
    if (!first) j += ",";
    j += "{\"id\":" + String((unsigned long)arc.run[i].runId) +
         ",\"ready\":" + String(ready ? "true" : "false") +
         ",\"state\":\"" + jsonEscape(String(item)) + "\"}";
    first = false;
  }
  j += "]}";
  httpServer.send(200, "application/json; charset=utf-8", j);
}

/** Приём телеметрии от измерительного узла. */
static void hTelemetry() {
  String body = httpServer.hasArg("plain") ? httpServer.arg("plain") : String("");
  if (body.length() == 0) { httpServer.send(400, "text/plain", "empty"); return; }

  tlm.phCathOut  = jsonNum(body, "ph_cath_out",  NAN);
  tlm.phAnodeOut = jsonNum(body, "ph_anode_out", NAN);
  tlm.ecCath     = jsonNum(body, "ec_cath",      NAN);
  tlm.ecAnode    = jsonNum(body, "ec_anode",     NAN);
  tlm.tempCath   = jsonNum(body, "t_cath",       NAN);
  tlm.tempAnode  = jsonNum(body, "t_anode",      NAN);
  tlm.psuVolt    = jsonNum(body, "psu_v",        NAN);
  tlm.psuCurr    = jsonNum(body, "psu_i",        NAN);
  tlm.rxCount++;
  tlm.lastMs = millis();

  // Накопление заряда: интегрируем ток по времени между кадрами.
  static uint32_t lastChargeMs = 0;
  if (run.phase == RUN_ACTIVE && isfinite(tlm.psuCurr)) {
    if (lastChargeMs != 0) {
      float dt = (millis() - lastChargeMs) / 1000.0f;
      if (dt > 0 && dt < 10.0f) sb.chargeC += tlm.psuCurr * dt;
    }
    lastChargeMs = millis();
  } else {
    lastChargeMs = 0;
  }
  httpServer.send(200, "application/json", "{\"ok\":true}");
}

static void hRunStart() {
  if (run.phase == RUN_ACTIVE) { httpServer.send(409, "text/plain; charset=utf-8", "опыт уже идёт"); return; }
  rlReset(nextRunId, 0.500f);
  sbReset(0.500f);
  run.phase = RUN_ACTIVE;
  run.startUnix = 0;
  httpServer.send(200, "text/plain; charset=utf-8", "опыт #" + String(nextRunId) + " начат");
}

static void hRunFinish() {
  if (run.phase != RUN_ACTIVE) { httpServer.send(409, "text/plain; charset=utf-8", "опыт не идёт"); return; }
  uint32_t dur = (millis() - bootMs) / 1000;
  rlFinishRun(dur);

  // Опыт уходит в архив сразу, даже без титрования: там он ждёт данных.
  ArchivedRun a{};
  a.runId = run.runId; a.durationSec = dur; a.volumeL = run.volumeL;
  a.chargeC = sb.chargeC; a.tempMeanC = tlm.tempCath;
  a.concByEc = NAN; a.etaByInstruments = NAN;
  a.hasInitial = run.hasInitial; a.hasFinal = run.hasFinal;
  a.phase = run.phase; a.valid = 1;
  snprintf(a.operatorName, sizeof(a.operatorName), "веб-интерфейс");
  raStore(a);

  fiscalWrite(FE_EXPERIMENT, "", "опыт завершён, ожидание титрования",
              dur, sb.chargeC, 0, run.volumeL, false);
  nextRunId++;
  httpServer.send(200, "text/plain; charset=utf-8",
              "опыт завершён. Отчёт будет доступен после ввода титрования");
}

/** Ввод данных титрования. Работает и для текущего опыта, и для архивного. */
static void hTitration() {
  uint32_t rid = httpServer.hasArg("run") ? httpServer.arg("run").toInt() : 0;
  uint32_t sec = httpServer.hasArg("sec") ? httpServer.arg("sec").toInt() : 0;
  float c  = httpServer.hasArg("c")  ? httpServer.arg("c").toFloat()  : NAN;
  float al = httpServer.hasArg("al") ? httpServer.arg("al").toFloat() / 1000.0f : 0.0f;

  if (!isfinite(c) || c < 0 || c > 20) {
    httpServer.send(400, "text/plain; charset=utf-8", "недопустимая концентрация");
    return;
  }

  bool ok = false;
  if (rid == run.runId && run.phase != RUN_IDLE) {
    InstrumentSnapshot s{};
    s.phValue = tlm.phCathOut; s.ecMSm = tlm.ecCath;
    s.tempC = tlm.tempCath; s.ecConcMolL = NAN; s.valid = 1;
    ok = rlAddTitration(sec, c, al, 0.4f, "веб", &s);
    if (sec > 0 && run.durationSec > 0 && sec >= run.durationSec) run.hasFinal = 1;
    if (run.phase == RUN_AWAIT_TITRATION) rlCompleteFromArchive();
  }
  bool okArc = raAddTitration(rid, sec, c, al, tlm.phCathOut, tlm.ecCath);
  if (okArc) raRecompute(rid, 1.0f);

  if (!ok && !okArc) { httpServer.send(404, "text/plain; charset=utf-8", "опыт не найден"); return; }

  char reason[32];
  snprintf(reason, sizeof(reason), "run %lu t=%lu c=%.4f",
           (unsigned long)rid, (unsigned long)sec, (double)c);
  fiscalWrite(FE_TITRATION, "", reason, sec, 0, 0, al, false);
  if (al > 0) fiscalWrite(FE_SAMPLE_TAKEN, "", reason, sec, 0, 0, al, false);

  httpServer.send(200, "text/plain; charset=utf-8", "данные внесены");
}

static void hReport() {
  uint32_t rid = httpServer.hasArg("run") ? httpServer.arg("run").toInt() : 0;
  static char buf[1600];
  size_t n = raFormatReport(rid, buf, sizeof(buf));
  if (n == 0) { httpServer.send(500, "text/plain; charset=utf-8", "не удалось сформировать"); return; }
  // Отметка о выпуске отчёта — фискальное событие: документ ушёл наружу.
  uint8_t i = raIndexOf(rid);
  if (i < RA_MAX_RUNS && arc.run[i].hasInitial && arc.run[i].hasFinal) {
    char r[32]; snprintf(r, sizeof(r), "run %lu", (unsigned long)rid);
    fiscalWrite(FE_REPORT_ISSUED, "", r, 0, 0, 0, 0, false);
  }
  httpServer.send(200, "text/plain; charset=utf-8", buf);
}

static void hDiagStart() {
  dsStart((millis() - bootMs) / 1000);
  fiscalWrite(FE_DIAG_RUN, "", "начат диагностический прогон", 0, 0, 0, 0, false);
  httpServer.send(200, "text/plain; charset=utf-8", ds.message);
}

static void hDiagConfirm() {
  if (dsConfirm((millis() - bootMs) / 1000))
    httpServer.send(200, "text/plain; charset=utf-8", "принято, идёт измерение");
  else
    httpServer.send(409, "text/plain; charset=utf-8", "шаг не ожидает подтверждения");
}

// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(300);
  bootMs = millis();

  Serial.println();
  Serial.println("============================================");
  Serial.printf ("  %s\n", PROJECT_NAME);
  Serial.printf ("  %s  STAMP %s\n", FW_VERSION, FW_STAMP);
  Serial.println("============================================");

  memStage("старт");

  netLoad();
  authInit();
  fiscalCounterLoad();

  calReset();
  gateReset();
  afeBindReset();
  raReset();
  rlReset(nextRunId, 0.500f);
  sbReset(0.500f);
  dsReset();

  // Каналы регистрируются заранее: состав уточнится по маске от узла (E-03).
  gateRegister("ph_cath_out",  MED_CATHOLYTE, PRF_NORMAL);
  gateRegister("ph_anode_out", MED_ANOLYTE,   PRF_NORMAL);
  afeBindRegister("ph_cath_out",  750e6f);
  afeBindRegister("ph_anode_out", 750e6f);

  memStage("модули");

  netBegin();
  memStage("сеть");

  httpServer.on("/",                 HTTP_GET,  hIndex);
  httpServer.on("/api/state",        HTTP_GET,  hState);
  httpServer.on("/api/telemetry",    HTTP_POST, hTelemetry);
  httpServer.on("/api/run/start",    HTTP_POST, hRunStart);
  httpServer.on("/api/run/finish",   HTTP_POST, hRunFinish);
  httpServer.on("/api/titration",    HTTP_POST, hTitration);
  httpServer.on("/api/report",       HTTP_GET,  hReport);
  httpServer.on("/api/diag/start",   HTTP_POST, hDiagStart);
  httpServer.on("/api/diag/confirm", HTTP_POST, hDiagConfirm);
  httpServer.onNotFound([]() { httpServer.send(404, "text/plain", "not found"); });
  httpServer.begin();

  memStage("веб-сервер");
  memFinalize();

  fiscalWrite(FE_BOOT, "", FW_STAMP, 0, 0, 0, 0, false);

  Serial.printf("[NET] режим %s, адрес %s\n",
                netModeStr(), WiFi.softAPIP().toString().c_str());
  Serial.println("[WEB] интерфейс доступен в браузере");
}

void loop() {
  httpServer.handleClient();
  netPoll();
  memPoll();

  // Подача отсчётов в диагностическую процедуру, если она запущена.
  static uint32_t lastDiagMs = 0;
  if (ds.step != DS_IDLE && ds.step != DS_DONE && millis() - lastDiagMs >= 1000) {
    lastDiagMs = millis();
    if (isfinite(tlm.phCathOut)) {
      // Перевод pH в милливольты для процедуры: она работает с сигналом.
      float mv = (7.0f - tlm.phCathOut) * DS_NERNST_25C * 1000.0f;
      dsFeed(mv, (millis() - bootMs) / 1000);
    }
  }
  delay(2);
}
