// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// СТЕНД АТТЕСТАЦИИ АНАЛОГОВОГО КАСКАДА (PH-4502C и аналоги)
// ----------------------------------------------------------------------------
// НАЗНАЧЕНИЕ. Отдельный скетч, заливается на узел ОДИН РАЗ для аттестации
// плат усилителей, после чего возвращается рабочая прошивка. Сделан отдельным,
// а не режимом рабочей прошивки, по двум причинам:
//   * во время аттестации на входе платы стоит резистор, а не электрод —
//     если бы это был режим рабочей прошивки, чужие значения могли попасть
//     в фискальный журнал и в телеметрию как настоящие измерения;
//   * стенд не требует ни Wi-Fi, ни USB Host, ни PSRAM — меньше того, что
//     может помешать во время тонкого измерения.
//
// НАСТРОЙКИ ARDUINO IDE:
//   Board: ESP32S3 Dev Module | PSRAM: любой | USB Mode: любой
//   Flash 16MB | Upload 921600 | Serial Monitor 115200
//
// *** ЧТО ИЗМЕНИЛОСЬ ПОСЛЕ УТОЧНЕНИЯ «НА ПЛАТАХ LM358» ***
// LM358 — биполярный ОУ, ток смещения 20 нА типовой (до 250 нА). Заказанный
// резистор 1 ГОм при таком токе даёт расчётное падение 20 В при питании 5 В,
// то есть НЕ ИЗМЕРИТ ток, а покажет упор в рельсу. Порог насыщения при
// 1 ГОм — 2.3 нА (расчёт tools/ib_method.py).
//
// Отсюда двухрезисторная методика:
//   R1 = 1 ГОм  — приёмочный тест. Нет насыщения -> вход полевой, каскад
//                 годен для pH; порог годности 10 пА виден как 10 мВ (80 LSB).
//   R2 = 10 МОм — измерение для биполярного входа. При 20 нА даёт 0.2 В,
//                 при 250 нА — 2.5 В, оба значения в линейной зоне.
// Одновременно два резистора дают проверку утечки монтажа: истинный ток от
// номинала не зависит, утечка — зависит.
//
// БЕЗ ЧЕГО ИЗМЕРЕНИЕ НЕДОСТОВЕРНО (проверяется программой, не человеком):
//   * коэффициент передачи каскада — иначе ток завышается ровно в K раз;
//   * прогрев не менее 10 минут — иначе дрейф войдёт в результат;
//   * отсутствие наводки — ловится по форме распределения отсчётов.
// ============================================================================

#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>

#include "afe_probe.h"

#define FW_VERSION   "build6.00-afe-probe"
#define FW_STAMP     "20260816-1200-afeprobe"
#define PROJECT_NAME "Electrolyzer Na2SO4 / стенд аттестации каскада"

// ---------------------------------------------------------------------------
// Аппаратная карта. Совпадает с рабочим узлом, чтобы не перепаивать стенд.
// ---------------------------------------------------------------------------
#define PIN_I2C_SDA   8
#define PIN_I2C_SCL   9
#define PIN_LED       21

// ADS1115: адреса и режимы
#define ADS_ADDR_A    0x48        // коробка А (анолит)
#define ADS_ADDR_K    0x49        // коробка К (католит)

// Регистры ADS1115
#define ADS_REG_CONV  0x00
#define ADS_REG_CONF  0x01

// Конфигурация: одиночное преобразование, FSR ±4.096 В, 250 SPS.
// ПОЧЕМУ 250 SPS, А НЕ 128. При 250 SPS пять отсчётов укладываются ровно в
// один период сети 50 Гц (5 × 4 мс = 20 мс), и наводка подавляется усреднением
// точно. При 128 SPS восемь отсчётов дают 3.1 периода — остаток периода
// вносит биение, которое выглядит как медленный дрейф.
#define ADS_CFG_BASE  0x8000      // OS: начать одиночное преобразование
#define ADS_CFG_PGA   0x0200      // ±4.096 В
#define ADS_CFG_MODE  0x0100      // одиночный режим
#define ADS_CFG_DR    0x00A0      // 250 SPS
#define ADS_CFG_COMP  0x0003      // компаратор отключён

// Мультиплексор входов ADS1115: дифференциальные пары
#define ADS_MUX_01    0x0000      // AIN0-AIN1
#define ADS_MUX_23    0x3000      // AIN2-AIN3

// LSB при FSR ±4.096 В
static const float ADS_LSB = 4.096f / 32768.0f;

// ---------------------------------------------------------------------------
// Каналы стенда. Соответствуют раскладке КОНФИГУРАЦИЯ_4_КАНАЛА.md.
// ---------------------------------------------------------------------------
struct ProbeChannel {
  const char* key;
  uint8_t     addr;
  uint16_t    mux;
  const char* place;
};

static const ProbeChannel CHANNELS[] = {
  { "ph_anode_in",  ADS_ADDR_A, ADS_MUX_01, "коробка А, плата 1 (вход анолита)"  },
  { "ph_anode_out", ADS_ADDR_A, ADS_MUX_23, "коробка А, плата 2 (выход анолита)" },
  { "ph_cath_in",   ADS_ADDR_K, ADS_MUX_01, "коробка К, плата 3 (вход католита)" },
  { "ph_cath_out",  ADS_ADDR_K, ADS_MUX_23, "коробка К, плата 4 (выход католита)"},
};
static const uint8_t CHANNEL_COUNT = sizeof(CHANNELS) / sizeof(CHANNELS[0]);

// Номиналы измерительных резисторов. Правятся под то, что реально куплено.
static float R_BIG   = 1.0e9f;    // RI40 1 ГОм 1 % — приёмочный тест
static float R_SMALL = 10.0e6f;   // 10 МОм — измерение при биполярном входе

// Результаты по каналам живут между командами: аттестация идёт поэтапно,
// оператор переставляет резисторы вручную.
static AfeReport reports[CHANNEL_COUNT];
static float     ibBigStore[CHANNEL_COUNT];    // ток, измеренный с R_BIG
static float     ibSmallStore[CHANNEL_COUNT];  // ток, измеренный с R_SMALL
static float     vZeroStore[CHANNEL_COUNT];    // ноль, общий для обоих замеров
static uint32_t  bootMs = 0;

static Preferences prefs;

// ---------------------------------------------------------------------------
// Низкий уровень: ADS1115
// ---------------------------------------------------------------------------
static bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static bool adsWriteConfig(uint8_t addr, uint16_t cfg) {
  Wire.beginTransmission(addr);
  Wire.write(ADS_REG_CONF);
  Wire.write((uint8_t)(cfg >> 8));
  Wire.write((uint8_t)(cfg & 0xFF));
  return Wire.endTransmission() == 0;
}

static bool adsReadRaw(uint8_t addr, int16_t* out) {
  Wire.beginTransmission(addr);
  Wire.write(ADS_REG_CONV);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((int)addr, 2) != 2) return false;
  uint16_t hi = Wire.read(), lo = Wire.read();
  *out = (int16_t)((hi << 8) | lo);
  return true;
}

/** Один дифференциальный отсчёт в вольтах. NAN при отказе шины. */
static float adsReadVolts(uint8_t addr, uint16_t mux) {
  uint16_t cfg = ADS_CFG_BASE | mux | ADS_CFG_PGA | ADS_CFG_MODE | ADS_CFG_DR | ADS_CFG_COMP;
  if (!adsWriteConfig(addr, cfg)) return NAN;
  delay(5);                                   // 250 SPS -> 4 мс + запас
  int16_t raw = 0;
  if (!adsReadRaw(addr, &raw)) return NAN;
  return (float)raw * ADS_LSB;
}

/**
 * Серия отсчётов с усреднением.
 * Число отсчётов кратно 5, чтобы каждая пятёрка накрывала ровно период сети.
 */
static AfeSeries takeSeries(uint8_t addr, uint16_t mux, uint16_t n) {
  AfeSeries s; afeSeriesInit(s); float m2 = 0.0f;
  if (n > AFE_MAX_SAMPLES) n = AFE_MAX_SAMPLES;
  for (uint16_t i = 0; i < n; i++) {
    float v = adsReadVolts(addr, mux);
    afeSeriesAdd(s, v, m2);
    delay(1);
  }
  afeSeriesFinish(s, m2);
  return s;
}

// ---------------------------------------------------------------------------
// Вывод
// ---------------------------------------------------------------------------
static void printSeries(const char* label, const AfeSeries& s) {
  Serial.printf("  %-22s среднее %8.5f В | СКО %7.1f мкВ | размах %7.1f мкВ | n=%u%s\n",
                label, s.mean, s.sd * 1e6f, (s.maxV - s.minV) * 1e6f, s.n,
                s.saturated ? " | НАСЫЩЕНИЕ" : "");
}

static void printBanner() {
  Serial.println();
  Serial.println("============================================================");
  Serial.printf ("  %s\n", PROJECT_NAME);
  Serial.printf ("  %s  STAMP %s\n", FW_VERSION, FW_STAMP);
  Serial.println("============================================================");
  Serial.printf ("  Резистор большой : %.3g Ом (приёмочный тест)\n", R_BIG);
  Serial.printf ("  Резистор малый   : %.3g Ом (для биполярного входа)\n", R_SMALL);
  Serial.printf ("  Порог годности   : %.0f пА\n", AFE_IB_LIMIT_PH * 1e12f);
  Serial.printf ("  Порог насыщения при %.3g Ом: %.2f нА\n",
                 R_BIG, AFE_LINEAR_SPAN / R_BIG * 1e9f);
  Serial.println();
  Serial.println("  ВНИМАНИЕ: перед измерением прогрейте платы не менее 10 минут");
  Serial.println("  и проверьте изоляцию коробок (GND-GND > 1 МОм).");
  Serial.println();
}

static void printHelp() {
  Serial.println("КОМАНДЫ");
  Serial.println("  scan            обнаружить ADS1115 на шине");
  Serial.println("  live <ch>       непрерывный вывод канала (любая клавиша — стоп)");
  Serial.println("  gain <ch> <v1> <v2>");
  Serial.println("                  определить коэффициент передачи по двум");
  Serial.println("                  известным напряжениям на входе, В");
  Serial.println("  zero <ch>       замер с ЗАКОРОЧЕННЫМ входом BNC");
  Serial.println("  big <ch>        замер с большим резистором (1 ГОм)");
  Serial.println("  small <ch>      замер с малым резистором (10 МОм)");
  Serial.println("  leak <ch>       сверить оба замера, оценить утечку монтажа");
  Serial.println("  drift <ch> <мин> наблюдение дрейфа заданное число минут");
  Serial.println("  report          сводка по всем каналам");
  Serial.println("  save / load     сохранить/прочитать результаты в NVS");
  Serial.println("  rset <big> <small>  задать номиналы резисторов, Ом");
  Serial.println("  help            эта справка");
  Serial.println();
  Serial.println("ПОРЯДОК РАБОТЫ ПО ОДНОМУ КАНАЛУ");
  Serial.println("  1. gain  — подать 2.0 и 3.0 В от делителя (сотни ом), найти K");
  Serial.println("  2. zero  — закоротить центральную жилу BNC на экран");
  Serial.println("  3. big   — поставить 1 ГОм вместо перемычки, подождать 2 мин");
  Serial.println("  4. small — заменить на 10 МОм (нужно, если big дал насыщение)");
  Serial.println("  5. leak  — сверка двух замеров");
  Serial.println("  6. report, save");
  Serial.println();
}

static int8_t channelByName(const String& s) {
  for (uint8_t i = 0; i < CHANNEL_COUNT; i++)
    if (s == CHANNELS[i].key) return (int8_t)i;
  long n = s.toInt();
  if (n >= 1 && n <= CHANNEL_COUNT && s.length() <= 2) return (int8_t)(n - 1);
  return -1;
}

// ---------------------------------------------------------------------------
// Команды
// ---------------------------------------------------------------------------
static void cmdScan() {
  Serial.println("Сканирование шины I2C:");
  uint8_t found = 0;
  for (uint8_t a = 0x08; a < 0x78; a++) {
    if (i2cPresent(a)) {
      Serial.printf("  найдено устройство 0x%02X", a);
      if (a == ADS_ADDR_A) Serial.print("  <- ADS1115 коробки А");
      if (a == ADS_ADDR_K) Serial.print("  <- ADS1115 коробки К");
      Serial.println();
      found++;
    }
  }
  if (!found) {
    Serial.println("  НИЧЕГО НЕ НАЙДЕНО. Проверьте питание плат, SDA/SCL, подтяжки.");
    return;
  }
  // Отсутствие ожидаемого адреса важнее наличия лишнего: без него канал мёртв.
  if (!i2cPresent(ADS_ADDR_A)) Serial.println("  ВНИМАНИЕ: нет ADS1115 коробки А (0x48)");
  if (!i2cPresent(ADS_ADDR_K)) Serial.println("  ВНИМАНИЕ: нет ADS1115 коробки К (0x49)");
}

static void cmdLive(int8_t ch) {
  const ProbeChannel& c = CHANNELS[ch];
  Serial.printf("Канал %s (%s). Любой символ — стоп.\n", c.key, c.place);
  while (!Serial.available()) {
    AfeSeries s = takeSeries(c.addr, c.mux, 5);     // ровно период сети
    Serial.printf("  %8.5f В  (%+9.3f мВ от 2.5 В)%s\n",
                  s.mean, (s.mean - AFE_VMID_NOMINAL) * 1000.0f,
                  s.saturated ? "  НАСЫЩЕНИЕ" : "");
    delay(400);
  }
  while (Serial.available()) Serial.read();
}

static void cmdGain(int8_t ch, float v1, float v2) {
  const ProbeChannel& c = CHANNELS[ch];
  Serial.printf("Определение коэффициента передачи канала %s\n", c.key);
  Serial.println("  ИСТОЧНИК ДОЛЖЕН БЫТЬ НИЗКООМНЫМ (делитель из резисторов");
  Serial.println("  в сотни ом). На высокоомном источнике входной ток создаст");
  Serial.println("  собственное падение и исказит наклон.");

  Serial.printf("  Подайте на вход %.3f В и нажмите Enter...\n", v1);
  while (!Serial.available()) delay(50);
  while (Serial.available()) Serial.read();
  AfeSeries s1 = takeSeries(c.addr, c.mux, AFE_SAMPLES);
  printSeries("точка 1", s1);

  Serial.printf("  Подайте на вход %.3f В и нажмите Enter...\n", v2);
  while (!Serial.available()) delay(50);
  while (Serial.available()) Serial.read();
  AfeSeries s2 = takeSeries(c.addr, c.mux, AFE_SAMPLES);
  printSeries("точка 2", s2);

  float k = NAN, resid = NAN;
  if (!afeComputeGain(v1, s1.mean, v2, s2.mean, &k, &resid)) {
    Serial.println("  ОТКАЗ: точки слишком близки либо наклон неправдоподобен.");
    Serial.println("  Разнесите напряжения не менее чем на 0.5 В.");
    return;
  }
  reports[ch].gainK = k;
  reports[ch].gainResidual = resid;
  Serial.printf("  K = %.4f\n", k);
  if (fabsf(k - 1.0f) > 0.02f)
    Serial.printf("  Каскад усиливает. Без учёта K ток был бы завышен в %.2f раза.\n", k);
  else
    Serial.println("  Каскад повторитель (K близок к 1).");
}

static void cmdZero(int8_t ch) {
  const ProbeChannel& c = CHANNELS[ch];
  Serial.printf("Замер НУЛЯ канала %s: вход BNC должен быть ЗАКОРОЧЕН.\n", c.key);
  AfeSeries s = takeSeries(c.addr, c.mux, AFE_SAMPLES);
  printSeries("ноль", s);

  char why[112] = {0};
  if (!afeSeriesUsable(s, why, sizeof(why))) {
    Serial.printf("  ОТКАЗ: %s\n", why);
    Serial.println("  Результат НЕ сохранён.");
    return;
  }
  vZeroStore[ch] = s.mean;
  reports[ch].vZero = s.mean;
  reports[ch].noiseSd = s.sd;
  Serial.printf("  Ноль сохранён: %.5f В (смещение %+.1f мВ от номинала 2.5 В)\n",
                s.mean, (s.mean - AFE_VMID_NOMINAL) * 1000.0f);
  if (fabsf(s.mean - AFE_VMID_NOMINAL) > 0.100f)
    Serial.println("  Смещение велико. Это не мешает измерению тока, но проверьте POT1.");
}

/** Общая часть замера с резистором. big=true — большой номинал. */
static void measureWithResistor(int8_t ch, bool big) {
  const ProbeChannel& c = CHANNELS[ch];
  float R = big ? R_BIG : R_SMALL;

  if (!isfinite(vZeroStore[ch])) {
    Serial.println("  ОТКАЗ: сначала выполните zero (замер с закороченным входом).");
    Serial.println("  Без нуля падение на резисторе не выделить из смещения платы.");
    return;
  }
  Serial.printf("Замер канала %s с резистором %.3g Ом.\n", c.key, R);
  Serial.println("  Резистор должен стоять между центральной жилой BNC и экраном.");
  Serial.println("  Выдержка после установки — не менее 2 минут.");

  AfeSeries s = takeSeries(c.addr, c.mux, AFE_SAMPLES);
  printSeries("с резистором", s);

  AfeReport& r = reports[ch];
  snprintf(r.channel, sizeof(r.channel), "%s", c.key);
  r.rOhm = R;
  r.vResistor = s.mean;
  r.saturated = s.saturated;

  // Форму распределения проверяем всегда, но при насыщении отказ не выносим:
  // насыщение — это законный результат приёмочного теста, а не сбой.
  char why[112] = {0};
  if (!s.saturated && !afeSeriesUsable(s, why, sizeof(why))) {
    Serial.printf("  ОТКАЗ: %s\n", why);
    r.verdict = AFE_V_INVALID;
    snprintf(r.reason, sizeof(r.reason), "%s", why);
    return;
  }

  r.ibAmp = afeComputeIb(r.vZero, r.vResistor, R, r.gainK);
  r.ibRelU = afeIbRelU(r.vResistor - r.vZero, s.sd, s.n, 50e-6f, 0.01f, 0.005f);
  afeJudge(r);

  if (big) ibBigStore[ch] = r.ibAmp; else ibSmallStore[ch] = r.ibAmp;

  Serial.printf("  ВЕРДИКТ: %s\n", AFE_VERDICT_NAME[r.verdict]);
  Serial.printf("  %s\n", r.reason);

  if (r.verdict == AFE_V_SATURATED) {
    Serial.println();
    Serial.println("  Это ожидаемый исход для LM358 и других биполярных ОУ.");
    Serial.printf ("  Повторите командой  small %s  с резистором %.3g Ом.\n",
                   c.key, R_SMALL);
    return;
  }
  if (isfinite(r.ibAmp)) {
    Serial.printf("  Ib = %.3f пА, неопределённость %.1f %%\n",
                  r.ibAmp * 1e12f, r.ibRelU * 100.0f);
    // Перевод в понятную по месту величину — главное число для решения.
    Serial.println("  Ошибка pH, которую даст этот каскад:");
    struct { const char* n; float R; } el[] = {
      { "ЭСК-10603/7 (80 МОм)",  80e6f  },
      { "ЭЛИС-112Na (200 МОм)",  200e6f },
      { "ЭСЛ-63-07 (500 МОм)",   500e6f },
    };
    for (auto& e : el) {
      float err = afeErrorInPh(r.ibAmp, e.R);
      Serial.printf("    %-24s %8.3f pH%s\n", e.n, err,
                    err > 14.0f ? "  <- больше всей шкалы" : "");
    }
  }
}

static void cmdLeak(int8_t ch) {
  Serial.printf("Проверка утечки монтажа, канал %s\n", CHANNELS[ch].key);
  float ibB = ibBigStore[ch], ibS = ibSmallStore[ch];
  if (!isfinite(ibB) || !isfinite(ibS)) {
    Serial.println("  ОТКАЗ: нужны оба замера — big и small — без насыщения.");
    Serial.println("  Если big ушёл в насыщение, утечку этим методом не проверить:");
    Serial.println("  возьмите вторую пару номиналов, например 10 МОм и 1 МОм.");
    return;
  }
  Serial.printf("  Ib(%.3g Ом) = %.3f пА\n", R_BIG, ibB * 1e12f);
  Serial.printf("  Ib(%.3g Ом) = %.3f пА\n", R_SMALL, ibS * 1e12f);
  float leak = afeEstimateLeak(ibB, R_BIG, ibS, R_SMALL);
  reports[ch].leakRatio = (ibS > 0) ? ibB / ibS : NAN;
  if (isinf(leak)) {
    Serial.println("  Утечки не обнаружено: токи совпали в пределах 2 %.");
  } else if (!isfinite(leak)) {
    Serial.println("  Оценить не удалось: данные противоречивы.");
  } else {
    Serial.printf("  ОБНАРУЖЕНА УТЕЧКА: сопротивление около %.2f ГОм\n", leak / 1e9f);
    Serial.printf("  Она занижает результат с %.3g Ом на %.0f %%.\n",
                  R_BIG, (1.0f - leak / (R_BIG + leak)) * 100.0f);
    Serial.println("  Отмойте плату спиртом, просушите, повторите замер.");
    Serial.println("  Достоверным считайте результат с МАЛЫМ резистором.");
  }
}

static void cmdDrift(int8_t ch, uint16_t minutes) {
  const ProbeChannel& c = CHANNELS[ch];
  if (minutes < 1) minutes = 1;
  if (minutes > 120) minutes = 120;
  Serial.printf("Наблюдение дрейфа канала %s в течение %u мин.\n", c.key, minutes);
  Serial.println("  Вход оставьте в том состоянии, в котором будет измерение.");
  uint32_t t0 = millis();
  float first = NAN, last = NAN, mn = 1e30f, mx = -1e30f;
  uint32_t nextReport = 0;
  while (millis() - t0 < (uint32_t)minutes * 60000UL) {
    AfeSeries s = takeSeries(c.addr, c.mux, 25);
    if (!isfinite(first)) first = s.mean;
    last = s.mean;
    if (s.mean < mn) mn = s.mean;
    if (s.mean > mx) mx = s.mean;
    uint32_t el = (millis() - t0) / 1000;
    if (el >= nextReport) {
      Serial.printf("  %4lu с: %8.5f В | от начала %+7.1f мкВ | размах %7.1f мкВ\n",
                    (unsigned long)el, s.mean, (s.mean - first) * 1e6f, (mx - mn) * 1e6f);
      nextReport = el + 30;
    }
    delay(500);
  }
  float drift = last - first;
  reports[ch].driftV = fabsf(drift);
  Serial.printf("  Дрейф за %u мин: %+.1f мкВ (размах %.1f мкВ)\n",
                minutes, drift * 1e6f, (mx - mn) * 1e6f);
  // Критерий ТЗ: дрейф не более ±1 мВ.
  Serial.printf("  Критерий ТЗ (±1000 мкВ): %s\n",
                fabsf(drift) <= 1e-3f ? "ВЫПОЛНЕН" : "НЕ ВЫПОЛНЕН");
  // Пересчёт в pH делает число осмысленным без калькулятора.
  Serial.printf("  В единицах pH это %.4f\n", fabsf(drift) / 0.059159f);
}

static void cmdReport() {
  Serial.println();
  Serial.println("================== СВОДКА ПО КАНАЛАМ ==================");
  Serial.printf("%-14s %8s %10s %12s %s\n", "канал", "K", "ноль,В", "Ib", "вердикт");
  for (uint8_t i = 0; i < CHANNEL_COUNT; i++) {
    const AfeReport& r = reports[i];
    char ibs[24];
    if (isfinite(r.ibAmp)) {
      if (r.ibAmp >= 1e-9f) snprintf(ibs, sizeof(ibs), "%.2f нА", r.ibAmp * 1e9f);
      else                  snprintf(ibs, sizeof(ibs), "%.2f пА", r.ibAmp * 1e12f);
    } else {
      snprintf(ibs, sizeof(ibs), "—");
    }
    Serial.printf("%-14s %8.4f %10.5f %12s %s\n",
                  CHANNELS[i].key, r.gainK, r.vZero, ibs,
                  AFE_VERDICT_NAME[r.verdict]);
  }
  Serial.println("-------------------------------------------------------");

  // Итог формулируется как решение, а не как набор чисел: оператору нужен
  // ответ «что делать», а не таблица.
  uint8_t good = 0, bad = 0, unknown = 0;
  for (uint8_t i = 0; i < CHANNEL_COUNT; i++) {
    switch (reports[i].verdict) {
      case AFE_V_GOOD: good++; break;
      case AFE_V_MARGINAL: case AFE_V_BIPOLAR: case AFE_V_SATURATED: bad++; break;
      default: unknown++; break;
    }
  }
  Serial.printf("Годных для pH: %u | непригодных: %u | не измерено: %u\n", good, bad, unknown);
  if (bad) {
    Serial.println();
    Serial.println("ЧТО ДЕЛАТЬ С НЕПРИГОДНЫМИ КАНАЛАМИ");
    Serial.println("  Плата с биполярным входом (LM358) не годится для стеклянного");
    Serial.println("  pH-электрода: при 20 нА и 500 МОм смещение составит 10 В.");
    Serial.println("  Варианты:");
    Serial.println("   1) заменить входной ОУ на LMC662/TLC2262 (панелька DIP-8);");
    Serial.println("   2) собрать свой повторитель, плату использовать как корпус;");
    Serial.println("   3) оставить платы для ОВП: там электрод низкоомный (<1 кОм),");
    Serial.println("      и входной ток 20 нА даёт всего 20 мкВ.");
  }
  Serial.println("=======================================================");
}

// ---------------------------------------------------------------------------
// Сохранение в NVS. Нужно, чтобы результат пережил перезагрузку: аттестация
// четырёх плат с прогревом занимает часы, и терять её из-за сброса нельзя.
// ---------------------------------------------------------------------------
static void cmdSave() {
  prefs.begin("afeprobe", false);
  prefs.putBytes("reports", reports, sizeof(reports));
  prefs.putBytes("ibbig",   ibBigStore, sizeof(ibBigStore));
  prefs.putBytes("ibsml",   ibSmallStore, sizeof(ibSmallStore));
  prefs.putBytes("vzero",   vZeroStore, sizeof(vZeroStore));
  prefs.putFloat("rbig",    R_BIG);
  prefs.putFloat("rsml",    R_SMALL);
  prefs.end();
  Serial.println("Результаты сохранены в NVS.");
}

static void cmdLoad() {
  prefs.begin("afeprobe", true);
  size_t n = prefs.getBytesLength("reports");
  if (n == sizeof(reports)) {
    prefs.getBytes("reports", reports, sizeof(reports));
    prefs.getBytes("ibbig",   ibBigStore, sizeof(ibBigStore));
    prefs.getBytes("ibsml",   ibSmallStore, sizeof(ibSmallStore));
    prefs.getBytes("vzero",   vZeroStore, sizeof(vZeroStore));
    R_BIG   = prefs.getFloat("rbig",  R_BIG);
    R_SMALL = prefs.getFloat("rsml",  R_SMALL);
    Serial.println("Результаты загружены из NVS.");
  } else {
    Serial.println("В NVS нет сохранённых результатов.");
  }
  prefs.end();
}

// ---------------------------------------------------------------------------
static void handleLine(String line) {
  line.trim();
  if (!line.length()) return;

  int sp1 = line.indexOf(' ');
  String cmd = (sp1 < 0) ? line : line.substring(0, sp1);
  String rest = (sp1 < 0) ? String("") : line.substring(sp1 + 1);
  rest.trim();

  if (cmd == "help" || cmd == "?") { printHelp(); return; }
  if (cmd == "scan") { cmdScan(); return; }
  if (cmd == "report") { cmdReport(); return; }
  if (cmd == "save") { cmdSave(); return; }
  if (cmd == "load") { cmdLoad(); return; }

  if (cmd == "rset") {
    int sp = rest.indexOf(' ');
    if (sp < 0) { Serial.println("Формат: rset <большой> <малый>, Ом"); return; }
    float a = rest.substring(0, sp).toFloat();
    float b = rest.substring(sp + 1).toFloat();
    if (!(a > 0) || !(b > 0) || !(a > b)) {
      Serial.println("ОТКАЗ: номиналы должны быть положительны, первый — больше второго.");
      return;
    }
    R_BIG = a; R_SMALL = b;
    Serial.printf("Номиналы заданы: %.3g и %.3g Ом\n", R_BIG, R_SMALL);
    Serial.printf("Порог насыщения при большом: %.2f нА\n", AFE_LINEAR_SPAN / R_BIG * 1e9f);
    return;
  }

  // Дальше идут команды с номером канала
  int sp2 = rest.indexOf(' ');
  String chs = (sp2 < 0) ? rest : rest.substring(0, sp2);
  String args = (sp2 < 0) ? String("") : rest.substring(sp2 + 1);
  int8_t ch = channelByName(chs);
  if (ch < 0) {
    Serial.println("Не указан канал. Допустимо имя или номер 1..4:");
    for (uint8_t i = 0; i < CHANNEL_COUNT; i++)
      Serial.printf("  %u = %-14s %s\n", i + 1, CHANNELS[i].key, CHANNELS[i].place);
    return;
  }
  if (!i2cPresent(CHANNELS[ch].addr)) {
    Serial.printf("ОТКАЗ: ADS1115 0x%02X не отвечает. Питание платы подано?\n",
                  CHANNELS[ch].addr);
    return;
  }

  if (cmd == "live")  { cmdLive(ch); return; }
  if (cmd == "zero")  { cmdZero(ch); return; }
  if (cmd == "big")   { measureWithResistor(ch, true);  return; }
  if (cmd == "small") { measureWithResistor(ch, false); return; }
  if (cmd == "leak")  { cmdLeak(ch); return; }
  if (cmd == "drift") { cmdDrift(ch, (uint16_t)args.toInt()); return; }
  if (cmd == "gain") {
    int s = args.indexOf(' ');
    if (s < 0) { Serial.println("Формат: gain <канал> <V1> <V2>"); return; }
    cmdGain(ch, args.substring(0, s).toFloat(), args.substring(s + 1).toFloat());
    return;
  }
  Serial.printf("Неизвестная команда «%s». help — справка.\n", cmd.c_str());
}

void setup() {
  Serial.begin(115200);
  delay(400);
  bootMs = millis();

  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);          // 100 кГц: длинные экранированные шлейфы

  for (uint8_t i = 0; i < CHANNEL_COUNT; i++) {
    memset(&reports[i], 0, sizeof(reports[i]));
    snprintf(reports[i].channel, sizeof(reports[i].channel), "%s", CHANNELS[i].key);
    reports[i].gainK = 1.0f;      // пока не измерен — считаем повторителем
    reports[i].ibAmp = NAN;
    reports[i].vZero = NAN;
    reports[i].verdict = AFE_V_UNKNOWN;
    ibBigStore[i] = NAN;
    ibSmallStore[i] = NAN;
    vZeroStore[i] = NAN;
  }

  printBanner();
  cmdScan();
  Serial.println();
  printHelp();
  Serial.print("> ");
}

void loop() {
  static String line;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (line.length()) { Serial.println(); handleLine(line); line = ""; Serial.print("> "); }
    } else {
      line += c;
      if (line.length() > 120) line = "";
    }
  }
  // Мигание раз в 2 с: признак, что стенд жив и ждёт команду.
  digitalWrite(PIN_LED, ((millis() / 1000) % 2) == 0);
  delay(10);
}
