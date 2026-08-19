// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// afe_registry.h — КАТАЛОГ УСИЛИТЕЛЕЙ И ВЫБОР КАСКАДА ПЕРЕД ГРАДУИРОВКОЙ
// ----------------------------------------------------------------------------
// ЗАЧЕМ. Оснащение идёт поэтапно: сейчас на столе 4 платы на LM358 и платы
// на AD620, позже появятся полевые буферы. Один и тот же канал за время
// наладки сменит два-три типа каскада. Требование заказчика: выбирать тип
// усилителя В НАСТРОЙКАХ, до градуировки и тестов, а не перепрошивкой.
//
// *** ПОЧЕМУ ЭТО НЕ ПРОСТО ПОЛЕ В КОНФИГУРАЦИИ ***
// Тип каскада определяет не «поправочный коэффициент», а САМУ ВОЗМОЖНОСТЬ
// измерения. Расчёт tools/lm358_limits.py:
//
//   LM358: Ib 45 нА, запас выхода до верхней рельсы 1.0 В
//          -> предельное сопротивление источника 22 МОм
//   pH-электроды: ЭСК-10603 80 МОм, ЭСЛ-63-07 750 МОм
//
// То есть LM358 на любом стеклянном электроде уходит в НАСЫЩЕНИЕ: сигнала
// нет вовсе. Градуировка при этом формально пройдёт (два буфера дадут две
// точки у рельсы), выдаст правдоподобные slope и offset, и канал начнёт
// показывать числа. Поэтому проверка совместимости обязана стоять ПЕРЕД
// градуировкой и блокировать её, а не корректировать результат после.
//
// ОТДЕЛЬНО ОТ experiment_gate.h. Там классы каскада служат статьёй бюджета
// неопределённости. Здесь — справочник физических параметров микросхем и
// правила допуска к работе. Разделено, потому что бюджет отвечает на вопрос
// «насколько точно», а этот модуль — на вопрос «работает ли вообще».
// ============================================================================
#pragma once

#define AFE_REGISTRY_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

// Крутизна Нернста при 25 °C, В/pH. Нужна для перевода вольтов в pH.
#define AFE_NERNST_25C 0.059159f

// ---------------------------------------------------------------------------
// КАТАЛОГ ТИПОВ УСИЛИТЕЛЕЙ
// Порядок записей менять можно: привязка к каналу хранится ПО ИМЕНИ, а не по
// индексу. Это тот же урок, что и в calibration.h: индекс enum как ключ в NVS
// приводит к тому, что вставка строки в середину молча меняет смысл настроек.
// ---------------------------------------------------------------------------
enum AmpTopology : uint8_t {
  TOPO_FOLLOWER = 0,   // повторитель/усилитель с одиночным входом
  TOPO_INSTRUMENT,     // инструментальный усилитель (дифференциальный вход)
  TOPO_BUFFERED_INA,   // полевой повторитель + инструментальный усилитель
  TOPO_EXTERNAL,       // внешний прибор с цифровым выходом
  TOPO_CONDUCTOMETER,  // генератор меандра + измеритель проводимости (EC)
};

struct AmpType {
  const char* key;          // устойчивый идентификатор для NVS и веб-формы
  const char* label;        // как показывать оператору
  float       ibAmp;        // типовой входной ток, А
  float       ibMaxAmp;     // предельный входной ток по паспорту, А
  uint8_t     topology;     // AmpTopology
  uint8_t     unipolar5V;   // 1 = работает от однополярных 5 В
  uint8_t     hasCmrr;      // 1 = подавляет синфазную помеху
  float       headroomV;    // запас выхода до рельсы от средней точки, В
  // Приоритет применения: 0 = уже на руках, 1 = дёшево и доступно,
  // 2 = заказывать, 3 = дорого/редко. Нужен для подсказки: среди каскадов,
  // одинаково пригодных по физике, выбирать надо доступный, а не совершенный.
  uint8_t     supply;
  const char* note;
};

// Порог, ниже которого разница в уходе не имеет практического смысла.
// 0.001 pH/°C при разбросе температуры опыта 5 °C даёт 0.005 pH — это уже
// меньше вклада стандартных образцов. Различать каскады ниже порога незачем.
#define AFE_DRIFT_NEGLIGIBLE 0.001f

// Каталог. Значения ibAmp — из документации производителей.
static const AmpType AMP_CATALOG[] = {
  // --- то, что уже есть на руках ---
  { "lm358", "LM358 (есть 4 шт)", 45e-9f, 250e-9f, TOPO_FOLLOWER, 1, 0, 1.00f, 0,
    "биполярный вход; предел источника 22 МОм — для pH-электрода мало" },
  { "ad620_direct", "AD620 напрямую (плата с регулировками)", 1e-9f, 2e-9f,
    TOPO_INSTRUMENT, 0, 1, 2.30f, 0,
    "инструментальный, КОСС 76 дБ; нужен вывод REF для однополярного питания" },
  { "ph4502c_unknown", "PH-4502C, ОУ не опознан", 65e-12f, 65e-12f,
    TOPO_FOLLOWER, 1, 0, 2.30f, 0,
    "принят худший вариант, пока Iвх не измерен стендом" },

  // --- то, что докупается ---
  { "mcp6002", "MCP6002 (CMOS, rail-to-rail)", 1e-12f, 20e-12f,
    TOPO_FOLLOWER, 1, 0, 2.45f, 1,
    "замена LM358 в панельке DIP-8, ~50 руб, лучший выбор по цене" },
  { "tlc2262", "TLC2262 (CMOS)", 1e-12f, 60e-12f, TOPO_FOLLOWER, 1, 0, 2.40f, 1,
    "то же назначение, rail-to-rail только по выходу" },
  { "lmc662", "LMC662 (CMOS)", 2e-12f, 20e-12f, TOPO_FOLLOWER, 1, 0, 2.30f, 2,
    "в наличии редко; MCP6002 не хуже" },
  { "mcp6002_ad620", "MCP6002 + AD620", 1e-12f, 20e-12f,
    TOPO_BUFFERED_INA, 1, 1, 2.30f, 1,
    "буфер снимает входной ток, AD620 даёт дифф. вход и КОСС" },
  { "lmc6001", "LMC6001 (электрометрический)", 25e-15f, 25e-12f,
    TOPO_FOLLOWER, 1, 0, 2.30f, 3, "для аттестуемых измерений" },
  { "ada4530", "ADA4530-1 (фемтоамперный)", 1e-15f, 20e-15f,
    TOPO_FOLLOWER, 1, 0, 2.30f, 3, "предел возможного, требует чистоты монтажа" },
  { "instrument", "внешний иономер (И-160МИ и др.)", 1e-15f, 1e-15f,
    TOPO_EXTERNAL, 1, 1, 3.00f, 3, "цифровой выход, свой аналоговый тракт" },

  // --- Платы кондуктометра LMV324B + CD4060BM (есть 2 комплекта) ---
  // Для EC входной ток ОУ значения не имеет: ячейка низкоомная (десятки ом —
  // единицы килоом). Ограничивает не Ib, а РАБОЧЕЕ ОКНО СОПРОТИВЛЕНИЯ ячейки,
  // заданное делителем на плате, и частота возбуждения. Поэтому пригодность
  // этих типов проверяется отдельной веткой ecCheckCell(), а не по Ib.
  // Плата опознана по маркировке "TDS Meter V1.0": это DFRobot SEN0244.
  // Официальная схема получена, поэтому номиналы ниже ФАКТИЧЕСКИЕ, а не
  // предположительные: R6 = 10 кОм последовательно с зондом, генератор
  // R1 = 100 кОм и C4 = 1 нФ (4348 Гц), внутреннее питание ±3 В
  // (LDO ME6206A30 + инвертор TPS60400).
  { "ec_sen0244_stock", "TDS Meter V1.0 (SEN0244), штатная", 1e-12f, 20e-12f,
    TOPO_CONDUCTOMETER, 1, 0, 2.30f, 0,
    "верх шкалы 1000 ppm = 2 мСм/см при K=1; нужна ячейка K=50, правок нет" },
};
static const uint8_t AMP_CATALOG_COUNT = sizeof(AMP_CATALOG) / sizeof(AMP_CATALOG[0]);

/** Поиск типа усилителя по имени. Возвращает индекс или AMP_CATALOG_COUNT. */
static uint8_t ampIndexOf(const char* key) {
  if (!key) return AMP_CATALOG_COUNT;
  for (uint8_t i = 0; i < AMP_CATALOG_COUNT; i++)
    if (strcmp(AMP_CATALOG[i].key, key) == 0) return i;
  return AMP_CATALOG_COUNT;
}

// ---------------------------------------------------------------------------
// ПРИВЯЗКА УСИЛИТЕЛЯ К КАНАЛУ
// ---------------------------------------------------------------------------
#define AFE_BIND_MAX 16

struct AfeBinding {
  char    channel[16];
  char    ampKey[20];      // ключ из каталога; пусто = не выбран
  float   sourceOhm;       // сопротивление источника из паспорта электрода
  float   measuredIbA;     // измеренный стендом ток; NAN = не измерялся
  float   gainK;           // коэффициент передачи каскада
  uint8_t confirmed;       // 1 = оператор подтвердил выбор в настройках
};

static AfeBinding afeBind[AFE_BIND_MAX];
static uint8_t    afeBindCount = 0;

static void afeBindReset() { memset(afeBind, 0, sizeof(afeBind)); afeBindCount = 0; }

static uint8_t afeBindIndexOf(const char* ch) {
  if (!ch) return AFE_BIND_MAX;
  for (uint8_t i = 0; i < afeBindCount; i++)
    if (strncmp(afeBind[i].channel, ch, sizeof(afeBind[i].channel)) == 0) return i;
  return AFE_BIND_MAX;
}

/** Регистрация канала. Усилитель НЕ выбран по умолчанию: молчаливый выбор
 *  типа каскада — это ровно та ошибка, ради предотвращения которой модуль
 *  написан. Пока тип не задан, градуировка запрещена. */
static uint8_t afeBindRegister(const char* channel, float sourceOhm) {
  uint8_t i = afeBindIndexOf(channel);
  if (i < AFE_BIND_MAX) return i;
  if (afeBindCount >= AFE_BIND_MAX) return AFE_BIND_MAX;
  AfeBinding& b = afeBind[afeBindCount];
  memset(&b, 0, sizeof(b));
  snprintf(b.channel, sizeof(b.channel), "%s", channel);
  b.ampKey[0] = '\0';
  b.sourceOhm = (isfinite(sourceOhm) && sourceOhm > 0) ? sourceOhm : 500e6f;
  b.measuredIbA = NAN;
  b.gainK = 1.0f;
  b.confirmed = 0;
  return afeBindCount++;
}

// ---------------------------------------------------------------------------
// ПРОВЕРКА СОВМЕСТИМОСТИ — ядро модуля
// ---------------------------------------------------------------------------
enum AfeFit : uint8_t {
  FIT_OK = 0,        // каскад пригоден
  FIT_MARGINAL,      // работает, но точность ограничена
  FIT_SATURATED,     // выход упрётся в рельсу — сигнала не будет
  FIT_NOT_SET,       // тип усилителя не выбран
  FIT_UNKNOWN_TYPE,  // в настройках указан отсутствующий в каталоге ключ
};

static const char* AFE_FIT_NAME[] = {
  "пригоден", "ограниченно пригоден", "НАСЫЩЕНИЕ",
  "усилитель не выбран", "неизвестный тип усилителя"
};

struct AfeFitResult {
  uint8_t fit;
  float   offsetV;      // ожидаемое смещение Ib*R, В
  float   offsetPh;     // оно же в единицах pH
  float   driftPhPerC;  // уход на 1 °C — то, что не снимается градуировкой
  float   maxSourceOhm; // предельное сопротивление для этого усилителя
  char    reason[160];   // 128 обрезало сообщение о насыщении посреди UTF-8
};

/**
 * Оценка пригодности каскада для конкретного источника.
 *
 * ТРИ ВЕЛИЧИНЫ, КОТОРЫЕ ЗДЕСЬ РАЗДЕЛЕНЫ И ЧАСТО ПУТАЮТСЯ:
 *   offsetV     — постоянное смещение Ib*R. Снимается градуировкой, само по
 *                 себе безвредно, но съедает запас выхода до рельсы.
 *   driftPhPerC — уход этого смещения на градус. НЕ снимается ничем:
 *                 сопротивление стеклянной мембраны падает вдвое на 8 °C,
 *                 и произведение Ib*R(T) плывёт вместе с ним.
 *   насыщение   — offsetV больше запаса выхода. Сигнала нет вовсе.
 * Именно последнее делает LM358 непригодным для pH, а не «низкая точность».
 */
static AfeFitResult afeCheckFit(const char* ampKey, float sourceOhm) {
  AfeFitResult r; memset(&r, 0, sizeof(r));
  r.offsetV = r.offsetPh = r.driftPhPerC = r.maxSourceOhm = NAN;

  if (!ampKey || !ampKey[0]) {
    r.fit = FIT_NOT_SET;
    snprintf(r.reason, sizeof(r.reason),
             "тип усилителя не выбран: укажите его в настройках канала");
    return r;
  }
  uint8_t ai = ampIndexOf(ampKey);
  if (ai >= AMP_CATALOG_COUNT) {
    r.fit = FIT_UNKNOWN_TYPE;
    snprintf(r.reason, sizeof(r.reason), "тип «%s» отсутствует в каталоге", ampKey);
    return r;
  }
  const AmpType& a = AMP_CATALOG[ai];
  if (!isfinite(sourceOhm) || sourceOhm < 0.0f) sourceOhm = 500e6f;

  // Для схем с полевым буфером на входе входной ток второго каскада течёт
  // через выход буфера, а не через электрод. Определяющим остаётся ток буфера.
  float ibEff = a.ibAmp;

  r.maxSourceOhm = a.headroomV / (a.ibMaxAmp > 0 ? a.ibMaxAmp : 1e-15f);
  r.offsetV  = ibEff * sourceOhm;
  r.offsetPh = r.offsetV / AFE_NERNST_25C;

  // Уход на градус: сопротивление мембраны падает вдвое на 8 °C,
  // то есть на 1 °C изменяется в 2^(1/8) раз ≈ на 8.3 %.
  float dR = sourceOhm * (1.0f - powf(2.0f, -1.0f / 8.0f));
  r.driftPhPerC = ibEff * dR / AFE_NERNST_25C;

  // Насыщение проверяется по ХУДШЕМУ току: разброс между экземплярами
  // у биполярных ОУ пятикратный, и рассчитывать на удачный экземпляр нельзя.
  float offsetWorst = a.ibMaxAmp * sourceOhm;
  if (offsetWorst > a.headroomV) {
    r.fit = FIT_SATURATED;
    snprintf(r.reason, sizeof(r.reason),
             "%s: при %.0f МОм смещение до %.2f В при запасе %.2f В — сигнала не будет",
             a.label, (double)(sourceOhm / 1e6f), (double)offsetWorst, (double)a.headroomV);
    return r;
  }
  // Порог 0.01 pH на градус: при типичном разбросе температуры в опыте 2-5 °C
  // это даёт 0.02-0.05 pH, что сопоставимо со всем бюджетом канала.
  if (r.driftPhPerC > 0.01f) {
    r.fit = FIT_MARGINAL;
    snprintf(r.reason, sizeof(r.reason),
             "%s: уход %.3f pH на градус — годен для контроля, не для измерения",
             a.label, (double)r.driftPhPerC);
    return r;
  }
  r.fit = FIT_OK;
  snprintf(r.reason, sizeof(r.reason), "%s: смещение %.1f мВ, уход %.4f pH/°C",
           a.label, (double)(r.offsetV * 1000.0f), (double)r.driftPhPerC);
  return r;
}

// ---------------------------------------------------------------------------
// КОНДУКТОМЕТРИЧЕСКИЙ КАНАЛ (EC) — ПРОВЕРКА ИНАЯ, ЧЕМ ДЛЯ ПОТЕНЦИОМЕТРИИ
// ---------------------------------------------------------------------------
// У pH-канала пригодность определяет входной ток. У EC он безразличен:
// ячейка низкоомная. Здесь ограничивают два независимых обстоятельства:
//
//   1) ОКНО ЧУВСТВИТЕЛЬНОСТИ ДЕЛИТЕЛЯ. Плата меряет сопротивление ячейки
//      делителем с последовательным резистором. Чувствительность максимальна
//      при R_яч ~ R_посл и падает в обе стороны. При R_яч = 10 Ом и
//      R_посл = 1 кОм изменение проводимости ВДВОЕ меняет выход на 0.5 % —
//      информации в сигнале просто нет, и калибровка бессильна.
//
//   2) ПОЛЯРИЗАЦИЯ ЭЛЕКТРОДОВ. Двойной слой у поверхности включён
//      последовательно с раствором. Его импеданс 1/(2*pi*f*C) должен быть
//      много меньше R_яч. При 1 кГц и R_яч = 10 Ом поляризация даёт 80 %
//      ошибки — больше самого измеряемого.
//
// Отсюда рабочее правило: сначала подобрать КОНСТАНТУ ЯЧЕЙКИ так, чтобы
// сопротивление попало в окно, и только потом настраивать частоту.

// Окно сопротивления ячейки, в котором делитель сохраняет чувствительность.
#define EC_R_MIN_OHM   100.0f
#define EC_R_MAX_OHM   10000.0f

// Предельный рабочий ток выхода ОУ. Проверка нужна для схем, где зонд
// подключён к выходу напрямую.
//
// ВАЖНАЯ ПОПРАВКА ПОСЛЕ ОПОЗНАНИЯ ПЛАТЫ. Для SEN0244 это ограничение НЕ
// работает: там последовательно с зондом стоит R6 = 10 кОм, и ток не
// превышает 0.3 мА при любом сопротивлении ячейки (паспортное потребление
// платы 3..6 мА это подтверждает). Ограничение задаётся не током, а ВЕРХОМ
// ДИАПАЗОНА: 1000 ppm = 2 мСм/см при штатном зонде K = 1, что соответствует
// сопротивлению 500 Ом. Проверять надо именно его.
// Прежний расчёт исходил из типовой схемы с R_посл ~ 1 кОм — это была
// ошибка обобщения, исправленная по официальной документации.
#define EC_I_MAX_A     0.020f

// Последовательный резистор зонда на плате SEN0244.
#define EC_SEN0244_RSER   10000.0f
// Минимальное сопротивление ячейки: верх диапазона платы.
#define EC_SEN0244_RMIN   500.0f

// ЧАСТОТА ВОЗБУЖДЕНИЯ — ИСПРАВЛЕНО ПОСЛЕ ПОВТОРНОГО ЧТЕНИЯ СХЕМЫ.
// Сначала я принял времязадающим R1 = 100 кОм и получил 4348 Гц генератора,
// то есть 272 Гц на зонде. Это неверно: R1 стоит у вывода 12 (RST) и служит
// подтяжкой сброса, а времязадающий — R2 = 6.8 кОм у выводов CLK.
// Проверка версии: производитель CD4060 требует Rs >= 2*Rtc. При Rtc = 100 кОм
// и Rs = 6.8 кОм правило нарушено в 30 раз — такая схема не работала бы.
// При Rtc = 6.8 кОм и Rs = 100 кОм оно выполняется с запасом.
//   f_генератора = 1/(2.3 * 6.8к * 1н) = 63.9 кГц
//   f_зонда (Q4, вывод 7) = 63.9к / 16 = ~4.0 кГц
// Следствие: правка платы (замена C4) НЕ НУЖНА — 4 кГц хватает для всех
// рассмотренных электродов, включая узкие кольца из 316L.
#define EC_SEN0244_RTC    6800.0f
#define EC_SEN0244_C4     1e-9f
#define EC_SEN0244_QOUT   4
// У CD4060 разрядов Q1..Q3 на корпусе НЕТ: выведены Q4..Q10 и Q12..Q14.
// Значит fosc/16 — максимум, доступный перепайкой перемычки.
#define EC_SEN0244_QMIN   4
// Допустимый вклад поляризации, доля от сопротивления раствора.
#define EC_POLAR_LIMIT 0.02f
// Удельная ёмкость двойного слоя гладкого металла, Ф/см².
#define EC_CDL_PER_CM2 20e-6f

// Материал электрода ячейки. Влияет на результат двояко:
//   * химическая стойкость в среде (нержавейка пассивируется в анолите,
//     и рост окисной плёнки МЕНЯЕТ константу ячейки во времени);
//   * коэффициент шероховатости — у графита активная площадь в разы больше
//     геометрической, ёмкость двойного слоя пропорционально выше, а значит
//     импеданс поляризации НИЖЕ. Это упрощает задачу: графиту нужна втрое
//     меньшая частота возбуждения, чем шлифованной нержавейке.
enum EcElectrodeMat : uint8_t {
  EC_MAT_STEEL = 0,     // нержавейка шлифованная
  EC_MAT_GRAPHITE,      // графит плотный (грифель H/2H, стержень батарейки)
  EC_MAT_GRAPHITE_POR,  // графит пористый
  EC_MAT_PLATINUM,      // платина / платинированный титан
  EC_MAT_COUNT
};

static const float EC_MAT_ROUGHNESS[EC_MAT_COUNT] = { 1.5f, 5.0f, 50.0f, 1.2f };
static const char* EC_MAT_NAME[EC_MAT_COUNT] = {
  "нержавейка", "графит плотный", "графит пористый", "платина"
};

// Стойкость материала в кислой среде (анолит pH 1-2). Нержавейка там
// пассивируется, и константа ячейки уплывает — это не мгновенный отказ,
// а медленный дрейф, который трудно заметить.
static bool ecMatAcidStable(uint8_t mat) {
  return mat == EC_MAT_GRAPHITE || mat == EC_MAT_GRAPHITE_POR || mat == EC_MAT_PLATINUM;
}

enum EcFit : uint8_t {
  EC_FIT_OK = 0,
  EC_FIT_TOO_CONDUCTIVE,   // раствор слишком проводящий: R ниже окна
  EC_FIT_TOO_PURE,         // раствор слишком чистый: R выше окна
  EC_FIT_POLARIZED,        // частота возбуждения недостаточна
  EC_FIT_OVERCURRENT,      // выход ОУ не прокачает такой ток
};

static const char* EC_FIT_NAME[] = {
  "пригоден", "раствор слишком проводящий для этой ячейки",
  "раствор слишком чистый для этой ячейки", "недостаточная частота возбуждения",
  "выход усилителя не прокачает ток"
};

struct EcFitResult {
  uint8_t fit;
  float   cellROhm;        // расчётное сопротивление ячейки
  float   polarPercent;    // вклад поляризации, %
  float   needFreqHz;      // частота, при которой поляризация укладывается
  float   suggestK;        // константа ячейки, попадающая в центр окна
  float   excCurrentA;     // ток возбуждения при R_посл = R_яч
  char    reason[160];
};

/**
 * Проверка кондуктометрического канала.
 *   sigmaMSm   — ожидаемая УЭП раствора, мСм/см
 *   cellK      — константа ячейки, 1/см
 *   electrodeAreaCm2 — площадь одного электрода, см²
 *   freqHz     — частота возбуждения
 */
static EcFitResult ecCheckCell(float sigmaMSm, float cellK,
                               float electrodeAreaCm2, float freqHz,
                               uint8_t mat = EC_MAT_STEEL,
                               float excVolts = 3.3f) {
  EcFitResult r; memset(&r, 0, sizeof(r));
  r.cellROhm = r.polarPercent = r.needFreqHz = r.suggestK = r.excCurrentA = NAN;

  if (!(sigmaMSm > 0.0f) || !isfinite(sigmaMSm) ||
      !(cellK > 0.0f)    || !isfinite(cellK)) {
    r.fit = EC_FIT_TOO_PURE;
    snprintf(r.reason, sizeof(r.reason), "некорректные исходные данные");
    return r;
  }

  float sigma = sigmaMSm * 1e-3f;            // См/см
  r.cellROhm = cellK / sigma;

  // Константа, дающая геометрический центр окна — подсказка для изготовления.
  float rMid = sqrtf(EC_R_MIN_OHM * EC_R_MAX_OHM);
  r.suggestK = rMid * sigma;

  // Ток возбуждения при оптимуме делителя (R_посл = R_яч).
  r.excCurrentA = excVolts / (2.0f * r.cellROhm);

  if (isfinite(electrodeAreaCm2) && electrodeAreaCm2 > 0.0f && freqHz > 0.0f) {
    float rough = (mat < EC_MAT_COUNT) ? EC_MAT_ROUGHNESS[mat] : 1.0f;
    float C = EC_CDL_PER_CM2 * electrodeAreaCm2 * rough;
    float Z = 1.0f / (2.0f * 3.14159265f * freqHz * C);
    r.polarPercent = Z / r.cellROhm * 100.0f;
    r.needFreqHz = 1.0f / (2.0f * 3.14159265f * C * EC_POLAR_LIMIT * r.cellROhm);
  }

  // Порядок проверок важен: сначала окно, потом частота. Если сопротивление
  // вне окна, требуемая частота теряет смысл — надо менять ячейку.
  // Ток проверяется ПЕРВЫМ: это ограничение самой платы, а не выбора
  // рабочей точки. Ячейку с R = 24 Ом не спасёт никакая настройка делителя —
  // выход ОУ физически не отдаст 69 мА.
  if (isfinite(r.excCurrentA) && r.excCurrentA > EC_I_MAX_A) {
    r.fit = EC_FIT_OVERCURRENT;
    float rNeed = excVolts / (2.0f * EC_I_MAX_A);
    snprintf(r.reason, sizeof(r.reason),
             "ток %.0f мА при пределе %.0f мА: нужна ячейка не менее %.0f Ом (K >= %.1f)",
             (double)(r.excCurrentA * 1000.0f), (double)(EC_I_MAX_A * 1000.0f),
             (double)rNeed, (double)(rNeed * sigma));
    return r;
  }
  if (r.cellROhm < EC_R_MIN_OHM) {
    r.fit = EC_FIT_TOO_CONDUCTIVE;
    snprintf(r.reason, sizeof(r.reason),
             "R ячейки %.0f Ом ниже окна %.0f Ом: нужна константа K >= %.1f вместо %.1f",
             (double)r.cellROhm, (double)EC_R_MIN_OHM, (double)r.suggestK, (double)cellK);
    return r;
  }
  if (r.cellROhm > EC_R_MAX_OHM) {
    r.fit = EC_FIT_TOO_PURE;
    snprintf(r.reason, sizeof(r.reason),
             "R ячейки %.0f Ом выше окна %.0f Ом: нужна константа K <= %.2f вместо %.1f",
             (double)r.cellROhm, (double)EC_R_MAX_OHM, (double)r.suggestK, (double)cellK);
    return r;
  }
  if (isfinite(r.polarPercent) && r.polarPercent > EC_POLAR_LIMIT * 100.0f) {
    r.fit = EC_FIT_POLARIZED;
    snprintf(r.reason, sizeof(r.reason),
             "поляризация %.1f %% при %.0f Гц: поднимите частоту до %.0f Гц",
             (double)r.polarPercent, (double)freqHz, (double)r.needFreqHz);
    return r;
  }
  r.fit = EC_FIT_OK;
  snprintf(r.reason, sizeof(r.reason), "R ячейки %.0f Ом, поляризация %.2f %%",
           (double)r.cellROhm, (double)(isfinite(r.polarPercent) ? r.polarPercent : 0.0f));
  return r;
}

/**
 * Проверка ячейки для платы SEN0244 (TDS Meter V1.0) по ФАКТИЧЕСКОЙ схеме.
 *
 * Отличается от общей ecCheckCell() тремя вещами:
 *   1) ток не проверяется — его ограничивает R6 = 10 кОм на плате;
 *   2) нижняя граница сопротивления задана ВЕРХОМ ДИАПАЗОНА платы
 *      (1000 ppm = 2 мСм/см при K = 1 -> 500 Ом), а не окном делителя;
 *   3) верхняя граница мягкая: слишком чистый раствор просто даёт малый
 *      сигнал, но плата при этом исправна.
 *
 * Возвращает ту же структуру, чтобы вызывающий код не разветвлялся.
 */
static EcFitResult ecCheckSen0244(float sigmaMSm, float cellK,
                                  float electrodeAreaCm2, float freqHz,
                                  uint8_t mat = EC_MAT_STEEL) {
  EcFitResult r; memset(&r, 0, sizeof(r));
  r.cellROhm = r.polarPercent = r.needFreqHz = r.suggestK = r.excCurrentA = NAN;

  if (!(sigmaMSm > 0.0f) || !isfinite(sigmaMSm) ||
      !(cellK > 0.0f) || !isfinite(cellK)) {
    r.fit = EC_FIT_TOO_PURE;
    snprintf(r.reason, sizeof(r.reason), "некорректные исходные данные");
    return r;
  }
  float sigma = sigmaMSm * 1e-3f;
  r.cellROhm = cellK / sigma;
  // Ток через зонд ограничен последовательным резистором платы.
  r.excCurrentA = 3.0f / (EC_SEN0244_RSER + r.cellROhm);
  // Константа, при которой самый проводящий раствор попадает на верх шкалы
  // с двукратным запасом.
  r.suggestK = 2.0f * EC_SEN0244_RMIN * sigma;

  if (isfinite(electrodeAreaCm2) && electrodeAreaCm2 > 0.0f && freqHz > 0.0f) {
    float rough = (mat < EC_MAT_COUNT) ? EC_MAT_ROUGHNESS[mat] : 1.0f;
    float C = EC_CDL_PER_CM2 * electrodeAreaCm2 * rough;
    float Z = 1.0f / (2.0f * 3.14159265f * freqHz * C);
    r.polarPercent = Z / r.cellROhm * 100.0f;
    r.needFreqHz = 1.0f / (2.0f * 3.14159265f * C * EC_POLAR_LIMIT * r.cellROhm);
  }

  // Перегрузка по верху шкалы — главное ограничение этой платы.
  if (r.cellROhm < EC_SEN0244_RMIN) {
    r.fit = EC_FIT_TOO_CONDUCTIVE;
    snprintf(r.reason, sizeof(r.reason),
             "R %.0f Ом ниже %.0f Ом: перегрузка шкалы, нужна K >= %.0f вместо %.1f",
             (double)r.cellROhm, (double)EC_SEN0244_RMIN,
             (double)r.suggestK, (double)cellK);
    return r;
  }
  if (isfinite(r.polarPercent) && r.polarPercent > EC_POLAR_LIMIT * 100.0f) {
    r.fit = EC_FIT_POLARIZED;
    snprintf(r.reason, sizeof(r.reason),
             "поляризация %.1f %% при %.0f Гц: нужно %.0f Гц (C4 = 100 пФ) либо графит",
             (double)r.polarPercent, (double)freqHz, (double)r.needFreqHz);
    return r;
  }
  r.fit = EC_FIT_OK;
  snprintf(r.reason, sizeof(r.reason),
           "R %.0f Ом, ток %.2f мА, поляризация %.2f %%",
           (double)r.cellROhm, (double)(r.excCurrentA * 1000.0f),
           (double)(isfinite(r.polarPercent) ? r.polarPercent : 0.0f));
  return r;
}

/**
 * Частота возбуждения SEN0244: генератор CD4060 делится выходом Qn.
 *   f = 1/(2.3 * Rtc * C) / 2^n
 * Времязадающий резистор — R2 = 6.8 кОм (не R1: тот подтягивает RST).
 *
 * Ограничение корпуса: разряды Q1..Q3 наружу не выведены, поэтому qOut
 * меньше 4 физически недостижим. Функция возвращает NAN, чтобы расчёт
 * «а если взять выход пораньше» не давал несуществующих частот.
 */
static float ecSen0244Freq(float rtcOhm, float cFarad, uint8_t qOut) {
  if (!(rtcOhm > 0.0f) || !(cFarad > 0.0f)) return NAN;
  if (qOut < EC_SEN0244_QMIN || qOut > 14) return NAN;
  float fosc = 1.0f / (2.3f * rtcOhm * cFarad);
  return fosc / (float)(1u << qOut);
}

/** Штатная частота платы без каких-либо переделок. */
static float ecSen0244FreqStock() {
  return ecSen0244Freq(EC_SEN0244_RTC, EC_SEN0244_C4, EC_SEN0244_QOUT);
}

/** Приведение УЭП к 25 °C. Без этого EC бессмыслен: проводимость растёт
 *  на ~2 %/°C, вдесятеро сильнее, чем меняется pH. */
static float ecCompensate(float sigmaMSm, float tempC, float alphaPerC) {
  if (!isfinite(sigmaMSm) || !isfinite(tempC)) return NAN;
  // Диапазон проверяется ЯВНО. Первая редакция полагалась на условие
  // |k| < 0.1, но при alpha = 0.02 и T = -500 °C множитель равен -9.5:
  // по модулю велик, проверку проходит, и функция возвращает физически
  // бессмысленное ОТРИЦАТЕЛЬНОЕ значение проводимости. Тест это поймал.
  if (tempC < -5.0f || tempC > 130.0f) return NAN;
  float k = 1.0f + alphaPerC * (tempC - 25.0f);
  if (k < 0.1f) return NAN;                 // множитель обязан быть положительным
  return sigmaMSm / k;
}

/** Выбор усилителя для канала. Возвращает false, если тип неизвестен —
 *  «сохранить и разобраться потом» здесь недопустимо. */
static bool afeSelectAmp(const char* channel, const char* ampKey) {
  uint8_t i = afeBindIndexOf(channel);
  if (i >= afeBindCount) return false;
  if (!ampKey || ampIndexOf(ampKey) >= AMP_CATALOG_COUNT) return false;
  snprintf(afeBind[i].ampKey, sizeof(afeBind[i].ampKey), "%s", ampKey);
  // Смена типа СБРАСЫВАЕТ подтверждение: оператор должен увидеть новую
  // оценку пригодности, а не унаследовать согласие с предыдущей.
  afeBind[i].confirmed = 0;
  return true;
}

/** Проверка выбранного каскада для канала. */
static AfeFitResult afeCheckChannel(const char* channel) {
  uint8_t i = afeBindIndexOf(channel);
  if (i >= afeBindCount) {
    AfeFitResult r; memset(&r, 0, sizeof(r));
    r.fit = FIT_NOT_SET;
    r.offsetV = r.offsetPh = r.driftPhPerC = r.maxSourceOhm = NAN;
    snprintf(r.reason, sizeof(r.reason), "канал «%s» не зарегистрирован", channel ? channel : "");
    return r;
  }
  return afeCheckFit(afeBind[i].ampKey, afeBind[i].sourceOhm);
}

/**
 * Подтверждение выбора оператором.
 *
 * ПОЧЕМУ НАСЫЩЕНИЕ НЕЛЬЗЯ ПОДТВЕРДИТЬ, А ОГРАНИЧЕННУЮ ПРИГОДНОСТЬ — МОЖНО.
 * Ограниченная пригодность означает «данные хуже, чем хотелось бы»; это
 * осознанный компромисс, и на этапе наладки он оправдан. Насыщение означает
 * «данных нет»; согласиться с этим невозможно, потому что согласие ничего
 * не изменит — прибор всё равно не измеряет.
 */
static bool afeConfirmSelection(const char* channel) {
  uint8_t i = afeBindIndexOf(channel);
  if (i >= afeBindCount) return false;
  AfeFitResult r = afeCheckFit(afeBind[i].ampKey, afeBind[i].sourceOhm);
  if (r.fit == FIT_OK || r.fit == FIT_MARGINAL) { afeBind[i].confirmed = 1; return true; }
  afeBind[i].confirmed = 0;
  return false;
}

/**
 * Разрешена ли ГРАДУИРОВКА канала.
 *
 * Ключевая защита модуля. Градуировка при насыщении формально проходит:
 * два буфера дают две точки у рельсы, вычисляются slope и offset, и канал
 * начинает выдавать правдоподобные числа, не имеющие отношения к пробе.
 * Поэтому проверка стоит ДО градуировки.
 */
static bool afeCalibrationAllowed(const char* channel, char* why, size_t wn) {
  uint8_t i = afeBindIndexOf(channel);
  if (i >= afeBindCount) {
    if (why && wn) snprintf(why, wn, "канал не зарегистрирован");
    return false;
  }
  AfeFitResult r = afeCheckFit(afeBind[i].ampKey, afeBind[i].sourceOhm);
  if (r.fit == FIT_NOT_SET || r.fit == FIT_UNKNOWN_TYPE) {
    if (why && wn) snprintf(why, wn, "%s", r.reason);
    return false;
  }
  if (r.fit == FIT_SATURATED) {
    if (why && wn)
      snprintf(why, wn, "градуировка бессмысленна: %s", r.reason);
    return false;
  }
  if (!afeBind[i].confirmed) {
    if (why && wn)
      snprintf(why, wn, "выбор усилителя не подтверждён оператором в настройках");
    return false;
  }
  if (why && wn) snprintf(why, wn, "%s", r.reason);
  return true;
}

/**
 * Подсказка: какой тип из каталога поставить на этот источник.
 *
 * ИСПРАВЛЕНО ПОСЛЕ РАЗБОРА ПЕРВОГО ПРОГОНА. Первая редакция выбирала строго
 * минимальный уход и предлагала для pH-электрода ADA4530-1 (~4000 руб), а для
 * ОВП — PH-4502C, при том что рядом лежат подходящие MCP6002 за 50 руб и уже
 * имеющиеся платы на LM358. Формально ответ был верен, практически — вреден.
 *
 * Правильный критерий двухступенчатый: сначала отсекаем непригодные по
 * физике, затем среди тех, чей уход НИЖЕ ПОРОГА ЗНАЧИМОСТИ, берём самый
 * доступный. Разница между 0.00001 и 0.001 pH/°C не влияет ни на один
 * результат, а разница в цене и наличии влияет прямо.
 */
static const char* afeSuggestAmp(float sourceOhm, uint8_t requireUnipolar5V) {
  const char* best = nullptr;
  uint8_t bestSupply = 255;
  float   bestDrift  = 1e30f;
  for (uint8_t i = 0; i < AMP_CATALOG_COUNT; i++) {
    const AmpType& a = AMP_CATALOG[i];
    if (requireUnipolar5V && !a.unipolar5V) continue;
    // ДЕФЕКТ, НАЙДЕННЫЙ ТЕСТОМ ПОСЛЕ ДОБАВЛЕНИЯ EC-ПЛАТ. Подсказка отбирала
    // кандидатов только по входному току и стала предлагать кондуктометр
    // (ec_lmv324_stock) для стеклянного pH-электрода: формально его Ib = 1 пА
    // и «пригоден», а доступность выше, чем у MCP6002. Но кондуктометр меряет
    // сопротивление переменным током, а не потенциал — это другой прибор.
    // Топологию надо проверять ДО всякой арифметики.
    if (a.topology == TOPO_CONDUCTOMETER) continue;
    AfeFitResult r = afeCheckFit(a.key, sourceOhm);
    if (r.fit != FIT_OK) continue;

    // Уход ниже порога значимости считаем одинаковым для всех кандидатов —
    // тогда решает доступность.
    float d = (r.driftPhPerC < AFE_DRIFT_NEGLIGIBLE) ? 0.0f : r.driftPhPerC;
    bool better = false;
    if (d < bestDrift - 1e-9f)                      better = true;
    else if (fabsf(d - bestDrift) <= 1e-9f && a.supply < bestSupply) better = true;
    if (better) { bestDrift = d; bestSupply = a.supply; best = a.key; }
  }
  return best;
}

/** Сводка по каналу для настроек и паспорта. */
static void afeDescribe(const char* channel, char* out, size_t on) {
  uint8_t i = afeBindIndexOf(channel);
  if (i >= afeBindCount) { snprintf(out, on, "канал не найден"); return; }
  const AfeBinding& b = afeBind[i];
  AfeFitResult r = afeCheckFit(b.ampKey, b.sourceOhm);
  snprintf(out, on, "%s | источник %.0f МОм | %s | %s",
           b.ampKey[0] ? b.ampKey : "усилитель не выбран",
           (double)(b.sourceOhm / 1e6f),
           AFE_FIT_NAME[r.fit],
           b.confirmed ? "подтверждён" : "не подтверждён");
}
