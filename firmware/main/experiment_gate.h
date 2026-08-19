// [build6.00] Electrolyzer Na2SO4 — Build 6
// ============================================================================
// experiment_gate.h — ПРОФИЛИ ОСНАЩЕНИЯ И ДОПУСК ОПЫТОВ ПО ТОЧНОСТИ
// ----------------------------------------------------------------------------
// ЗАЧЕМ ЭТОТ МОДУЛЬ ВООБЩЕ ПОЯВИЛСЯ.
//
// В Build 5 стенд либо работал, либо не работал. Не было среднего состояния:
// «оборудование смонтировано, показания идут, но их точность не позволяет
// считать выход по току». Именно это состояние опаснее отказа — оператор
// видит число с тремя знаками после запятой и верит ему.
//
// Расчёт (tools/profile_budget.py) даёт масштаб проблемы. Канал pH католита,
// собранный на имеющемся комплекте (плата PH-4502C + электрод 0..12 +
// нестабилизированный B0505S-1W), имеет U(k=2) = 1.88 pH. Это соответствует
// неопределённости концентрации NaOH в 7500 %. Число «pH = 12.734» на экране
// при этом выглядит совершенно убедительно.
//
// Поэтому вводится ПРОФИЛЬ ОСНАЩЕНИЯ: паспортная характеристика тракта,
// из которой вычисляется допустимый перечень опытов. Прошивка не даёт
// запустить опыт, требующий точности выше той, что обеспечивает железо.
//
// *** ГЛАВНОЕ СВОЙСТВО МОДЕЛИ: ПРОФИЛЬ — НЕ СПИСОК ПОКУПОК, А НАБОР КЛАССОВ ***
// Можно взять стекло из P3, а опору из P1 — модуль обязан посчитать смесь.
// Поэтому хранится не «номер профиля», а семь независимых кодов классов,
// а профиль P1..P4 — лишь предустановка, заполняющая эти семь полей.
//
// СВЯЗЬ С РАСЧЁТОМ. Константы ниже ВЫЧИСЛЕНЫ в tools/profile_budget.py и
// сверяются тестом tests/host/test_gate.cpp. Правка числа здесь без правки
// расчёта уронит тест — это сделано намеренно.
//
// ЧТО ВХОДИТ В БЮДЖЕТ, А ЧТО НЕТ (частая ошибка, допущенная в первой редакции
// расчёта и исправленная): двухточечная градуировка по буферам снимает ЛЮБОЕ
// постоянное смещение — падение Ib*R, разброс опоры, потенциал асимметрии.
// В бюджет входит только ОСТАТОК: уход этих величин между моментом
// градуировки и моментом измерения. Единственное исключение — щелочная
// ошибка стекла: в буферах 4.01/6.86/9.18 нет 0.5 M Na+, поэтому в рабочей
// точке католита она проявляется ЦЕЛИКОМ и градуировкой не снимается.
// Отсюда неочевидный практический вывод: стекло важнее усилителя.
// ============================================================================
#pragma once

#define EXPERIMENT_GATE_H_VERSION 600

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

// ---------------------------------------------------------------------------
// СЕМЬ КЛАССОВ КОМПОНЕНТОВ. Каждый — независимая статья бюджета.
// Значения u — стандартная неопределённость в pH (не расширенная).
// ---------------------------------------------------------------------------

// 1) Стекло измерительного электрода. Щелочная ошибка по Никольскому —
//    Эйзенману для католита 0.5 M NaOH (активность Na+ 0.34), pH 13.
enum GlassClass : uint8_t {
  GL_NA_12 = 0,      // натриевое стекло 0..12 (ЭСК-10603, ЭС-10603/7)
  GL_LI_14,          // литиевое 0..14 (ЭСЛ-63-07, ЭСК-10301/7, ЭСП-01-14)
  GL_LOWNA,          // низкощелочное литиевое (HI1053, InLab Expert Pro)
  GL_LOWNA_CORR,     // то же + вычисляемая поправка по измеренному [Na+]
  GL_COUNT
};

// 2) Аналоговый каскад. В бюджет входит не само падение Ib*R (снимается
//    градуировкой), а его температурный уход. Ib биполярных и JFET-входов
//    удваивается на каждые ~10 °C, сопротивление стеклянной мембраны за те же
//    10 °C падает примерно вдвое; эффекты частично гасят друг друга, но не
//    полностью — принят остаточный коэффициент 0.5.
enum AfeClass : uint8_t {
  AFE_4502C_UNKNOWN = 0,  // плата есть, ОУ не опознан -> принят худший TL081
  AFE_4502C_MEASURED,     // Iвх измерен резистором 1 ГОм и оказался <= 10 пА
  AFE_BUF_LMC662,         // самодельный буфер на LMC662/TLC2262 (2 пА)
  AFE_BUF_ELECTROMETER,   // LMC6001/OPA129 (25 фА)
  AFE_BUF_FEMTO,          // ADA4530-1/LMP7721 (1 фА)
  AFE_INSTRUMENT,         // лабораторный иономер (И-160МИ, Эксперт-001)
  // --- Классы для имеющихся плат на AD620 ---
  // AD620 — инструментальный усилитель с БИПОЛЯРНЫМ super-beta входом,
  // Ib 0.5 нА типовой, 2 нА предельный. Это в 10..40 раз лучше LM358, но
  // качественно то же самое: не полевой вход.
  AFE_AD620_DIRECT,       // AD620 прямо на электрод — только для НИЗКООМНЫХ
  AFE_BUF_LMC662_AD620,   // полевой повторитель + AD620: буфер решает Ib,
                          // AD620 даёт дифф. вход и подавление синфазной помехи
  AFE_COUNT
};

// 3) Опора смещения и питание. PH-4502C формирует 2.5 В делителем от
//    собственного питания, поэтому уход питания входит с коэффициентом 1/2.
enum PowerClass : uint8_t {
  PWR_B0505_RAW = 0,  // B0505S-1W без стабилизации — уход за опыт ~1 %
  PWR_LDO,            // + LDO 78L05/AMS1117 после развязки
  PWR_REF_LM4040,     // + ИОН LM4040-2.5, АЦП измеряет ОТНОСИТЕЛЬНО опоры
  PWR_REF_PRECISION,  // REF3025/LTC6655
  PWR_NOT_APPLICABLE, // измеряет внешний прибор, своей опоры нет
  PWR_COUNT
};

// 4) Стандартные образцы для градуировки.
enum BufferClass : uint8_t {
  BUF_HOUSE = 0,   // пакетики без паспорта
  BUF_GSO2,        // ГСО 2-го разряда
  BUF_GSO1,        // ГСО 1-го разряда
  BUF_GSO1_5PT,    // ГСО 1-го разряда, пятиточечная градуировка
  BUF_COUNT
};

// 5) Температура: остаточная ошибка ПОСЛЕ компенсации, то есть точность
//    самого термометра. Крутизна меняется 0.33 %/°C; в рабочей точке 6 pH
//    от изопотенциальной 1 °C стоит 0.020 pH.
enum TempClass : uint8_t {
  TC_NONE = 0,     // компенсации нет, среда гуляет ±5 °C
  TC_DS18B20,      // DS18B20 в потоке, ±0.5 °C
  TC_BATH,         // термостат ±0.2 °C
  TC_BATH_PREC,    // прецизионный термостат ±0.05 °C
  TC_COUNT
};

// 6) Периодичность градуировки — определяет накопленный дрейф электрода.
enum DriftClass : uint8_t {
  DR_WEEKLY = 0,
  DR_DAILY,
  DR_TWICE_SHIFT,
  DR_PER_RUN,      // до и после каждого опыта + сверка с прибором-арбитром
  // Фактический регламент заказчика: опыт идёт ~4 ч, калибровка каждые
  // ~10 опытов. Между калибровками проходит 40 ч РАБОТЫ в агрессивной среде.
  // При скорости дрейфа 3 мВ/сут (щелочной католит) это 5 мВ = 0.085 pH,
  // то есть u = 0.049 pH — статья становится ДОМИНИРУЮЩЕЙ (93 % бюджета).
  // Прежние классы этот случай не покрывали: DR_DAILY даёт 0.020.
  DR_EVERY_10_RUNS,
  DR_COUNT
};

// 7) АЦП.
enum AdcClass : uint8_t {
  ADC_1115_FSR6 = 0,  // ADS1115 ±6.144 В — 12 из 15 бит уходят на смещение 2.5 В
  ADC_1115_FSR05,     // ADS1115 ±0.512 В, дифференциально относительно опоры
  ADC_1220_24BIT,     // ADS1220
  ADC_INSTRUMENT,     // цифровой выход прибора
  ADC_COUNT
};

// ---------------------------------------------------------------------------
// ТАБЛИЦЫ ОСТАТОЧНЫХ НЕОПРЕДЕЛЁННОСТЕЙ, pH (стандартная u, k=1).
// Источник чисел — tools/profile_budget.py, сверяется test_gate.cpp.
// ---------------------------------------------------------------------------

// Католит: щелочная ошибка входит целиком.
static const float GL_U_CATHOLYTE[GL_COUNT] = {
  0.89147f,   // GL_NA_12       полная ошибка 1.544 pH — электрод вне диапазона
  0.07338f,   // GL_LI_14       полная 0.127 pH
  0.00838f,   // GL_LOWNA       полная 0.0145 pH
  0.00252f,   // GL_LOWNA_CORR  остаток 30 % от поправки
};

// Анолит (pH 1..2): щелочной ошибки нет. Вместо неё — дрейф диффузионного
// потенциала жидкостного ключа в концентрированной кислоте. Класс стекла
// косвенно кодирует и качество ключа, поэтому таблица та же по размеру.
static const float GL_U_ANOLYTE[GL_COUNT] = {
  0.01732f,   // керамический ключ, ±0.030 pH
  0.01732f,   // то же
  0.00577f,   // шлифованный/двойной ключ, ±0.010 pH
  0.00289f,   // двойной ключ + солевой мостик, ±0.005 pH
};

static const float AFE_U[AFE_COUNT] = {
  0.15859f,   // 4502C, ОУ не опознан
  0.02440f,   // 4502C с измеренным Iвх <= 10 пА
  0.00488f,   // LMC662
  0.00012f,   // LMC6001
  0.00000f,   // ADA4530-1
  0.00000f,   // прибор
  // AFE_AD620_DIRECT на ВЫСОКООМНОМ электроде. Ib 1 нА на 500 МОм даёт 0.5 В
  // смещения; само смещение снимается градуировкой, но его температурный уход
  // не снимается ничем: сопротивление стеклянной мембраны падает вдвое на
  // каждые 8 °C, и произведение Ib*R(T) плывёт вместе с ним.
  // Расчёт ad620_eval.py: при ±5 °C уход составляет 2.97 pH.
  // Значение внесено в таблицу, чтобы профиль с этим классом честно показывал
  // непригодность, а не отсутствовал в модели.
  1.71473f,   // AD620 напрямую (2.97/sqrt(3)) — для pH НЕПРИГОДЕН
  // Полевой повторитель + AD620. Ib инструментального усилителя течёт теперь
  // через выход буфера (~100 Ом) и даёт 0.1 мкВ. Остаётся только Ib самого
  // LMC662 на электроде — то же, что у AFE_BUF_LMC662, плюс пренебрежимый
  // вклад дрейфа AD620 при G=1.5 (0.0009 pH за 5 °C).
  0.00497f,
};

// Сопротивление источника, для которого посчитана таблица AFE_U.
// Все значения в ней получены умножением Ib на эту величину.
// ОБЪЯВЛЕНО ЗДЕСЬ, а не ниже: afeContributionAt() использует константу,
// и определение обязано идти раньше. Первая правка поставила его после —
// компилятор сразу это поймал ('AFE_U_REFERENCE_OHM was not declared').
#define AFE_U_REFERENCE_OHM  500e6f

// Типовой входной ток каждого класса каскада, А. Нужен для пересчёта вклада
// при температуре, отличной от 25 °C: таблица AFE_U посчитана для 25 °C
// и опорного сопротивления 500 МОм, а ток утечки CMOS удваивается каждые
// ~10 °C. Без этого модель не видит разницы между новым электродом в
// прохладном помещении и состаренным при 45 °C — а разница достигает 10 раз.
static const float AFE_IB[AFE_COUNT] = {
  65e-12f,    // 4502C, ОУ не опознан (принят TL081)
  10e-12f,    // 4502C с измеренным Iвх
  2e-12f,     // LMC662 / MCP6002
  25e-15f,    // LMC6001
  1e-15f,     // ADA4530-1
  1e-15f,     // прибор
  1e-9f,      // AD620 напрямую
  2e-12f,     // буфер + AD620: определяет ток буфера
};

/**
 * Дрейф электрода за произвольный интервал между калибровками.
 *
 * ЗАЧЕМ ФУНКЦИЯ, А НЕ ТАБЛИЦА. Регламент задаётся организацией работ:
 * «калибровка каждые N опытов длительностью T». Перечислить все сочетания
 * классами невозможно, а разница принципиальная — при 40 ч между
 * калибровками статья дрейфа съедает 93 % бюджета и обесценивает выбор
 * усилителя: между PH-4502C и ADA4530-1 итог отличается в третьем знаке.
 *
 * rateMvPerDay: скорость дрейфа потенциала асимметрии. Справочно
 *   1..3 мВ/сут в непрерывной работе, до 5 мВ/сут в агрессивной среде.
 *   Для щелочного католита принимается 3.
 *
 * Возвращает стандартную неопределённость, pH (равномерное распределение).
 */
static float calDriftU(float hoursBetweenCal, float rateMvPerDay) {
  if (!isfinite(hoursBetweenCal) || hoursBetweenCal < 0.0f) return NAN;
  if (!isfinite(rateMvPerDay) || rateMvPerDay < 0.0f) return NAN;
  const float S25 = 0.059159f;
  float mv = rateMvPerDay * hoursBetweenCal / 24.0f;
  return (mv / 1000.0f / S25) / 1.7320508f;
}

/**
 * ПОВТОРЯЕМОСТЬ внутри одного опыта против АБСОЛЮТНОЙ точности.
 *
 * Когда концентрацию даёт титрование, от pH требуется не абсолют, а
 * стабильность в пределах опыта: кривая pH(t) должна быть гладкой.
 * Дрейф за 4 ч втрое меньше, чем за 40, поэтому повторяемость
 * оказывается в разы лучше абсолютной точности того же канала.
 */
static float calRepeatabilityU(float runHours, float rateMvPerDay) {
  return calDriftU(runHours, rateMvPerDay);
}

/** Множитель тока утечки при отклонении от 25 °C: удвоение на каждые 10 °C. */
static float afeIbTempFactor(float tempC) {
  if (!isfinite(tempC)) return 1.0f;
  if (tempC < -40.0f || tempC > 125.0f) return NAN;
  return powf(2.0f, (tempC - 25.0f) / 10.0f);
}

/**
 * Вклад каскада с учётом ФАКТИЧЕСКОЙ температуры и сопротивления электрода.
 *
 * ЗАЧЕМ. Вопрос «брать ли ADA4530-1 вместо MCP6002» не имеет ответа в отрыве
 * от условий. Расчёт ada4530_realistic.py для канала pH католита (профиль P3):
 *
 *   новый электрод 750 МОм, 25 °C : 0.0296 -> 0.0287 pH   выигрыш   3 %
 *   новый электрод 750 МОм, 45 °C : 0.0410 -> 0.0287 pH   выигрыш  30 %
 *   через год 3 ГОм, 45 °C        : 0.1206 -> 0.0287 pH   выигрыш  76 %
 *   изношенный 8 ГОм, 45 °C       : 0.3136 -> 0.0287 pH   выигрыш  91 %
 *
 * То есть фемтоамперный ОУ — страховка от нагрева и старения, а не улучшение
 * сегодняшнего результата. Модель обязана это показывать, иначе выбор
 * делается вслепую.
 *
 * Множитель 0.5 — та же логика, что в базовой таблице: полное падение Ib*R
 * снимается градуировкой, в бюджет входит остаточный уход.
 */
static float afeContributionAt(uint8_t afe, float sourceOhm, float tempC) {
  if (afe >= AFE_COUNT) return 0.0f;
  float k = afeIbTempFactor(tempC);
  if (!isfinite(k)) return NAN;
  if (!isfinite(sourceOhm) || sourceOhm <= 0.0f) sourceOhm = AFE_U_REFERENCE_OHM;
  const float S25 = 0.059159f;
  return (AFE_IB[afe] * k * sourceOhm / S25) * 0.5f / 1.7320508f;
}

// Сопротивление источника, выше которого класс каскада считается непригодным.
// Для AD620 напрямую граница проходит по величине Ib*R и его температурного
// ухода: на 1 кОм вклад 1 мкВ, на 500 МОм — половина вольта.
#define AFE_LOWZ_LIMIT_OHM  100000.0f     // 100 кОм

/** Требует ли класс каскада низкоомного источника.
 *  Введено из-за AD620: плата отличная, но только для тех каналов, где
 *  сопротивление источника мало. Ошибка применения здесь не «ухудшает
 *  точность», а делает канал неработоспособным. */
static bool afeNeedsLowImpedance(uint8_t afe) {
  return afe == AFE_AD620_DIRECT;
}

/**
 * Вклад каскада с поправкой на РЕАЛЬНОЕ сопротивление источника.
 *
 * ЗАЧЕМ. Таблица AFE_U посчитана для стеклянного электрода 500 МОм. Для
 * платинового ОВП-электрода (1 Ом) она завышает вклад в 5·10⁸ раз: тест
 * показал «ОВП на AD620 даёт U = 3.43 pH», что физически бессмысленно —
 * на таком источнике входной ток не создаёт ничего измеримого.
 *
 * Вклад пропорционален произведению Ib·R, а Ib для класса фиксирован,
 * поэтому достаточно масштабировать таблицу отношением сопротивлений.
 * Ограничение сверху оставлено: для источника выше опорного вклад не
 * экстраполируется, потому что там начинают работать другие механизмы
 * (утечки монтажа, шунтирование входа), не описываемые этой моделью.
 */
static float afeContribution(uint8_t afe, float sourceOhm) {
  if (afe >= AFE_COUNT) return 0.0f;
  float base = AFE_U[afe];
  if (!isfinite(sourceOhm) || sourceOhm <= 0.0f) return base;
  float scale = sourceOhm / AFE_U_REFERENCE_OHM;
  if (scale > 1.0f) scale = 1.0f;      // выше опорного не экстраполируем
  return base * scale;
}

static const float PWR_U[PWR_COUNT] = {
  0.24398f,   // B0505S без стабилизации
  0.02440f,   // LDO
  0.00366f,   // LM4040 + дифф.
  0.00073f,   // REF3025/LTC6655
  0.00020f,   // прибор
};

static const float BUF_U[BUF_COUNT]  = { 0.02000f, 0.01000f, 0.00500f, 0.00300f };
static const float TC_U[TC_COUNT]    = { 0.05716f, 0.00572f, 0.00229f, 0.00057f };
static const float DR_U[DR_COUNT]    = { 0.05000f, 0.02000f, 0.00800f, 0.00400f,
                                         0.04880f };  // 40 ч между калибровками
static const float ADC_U[ADC_COUNT]  = { 0.00317f, 0.00026f, 0.00001f, 0.00058f };

// ---------------------------------------------------------------------------
// ПАСПОРТ КАНАЛА
// ---------------------------------------------------------------------------

// Среда определяет, какую таблицу стекла применять. Это не косметика:
// один и тот же комплект даёт U = 1.88 pH в католите и 0.60 pH в анолите.
enum Medium : uint8_t { MED_ANOLYTE = 0, MED_CATHOLYTE, MED_NEUTRAL, MED_COUNT };

struct ChannelProfile {
  char    key[16];        // имя канала, совпадает с ключом calibration.h
  uint8_t medium;         // Medium
  uint8_t glass;          // GlassClass
  uint8_t afe;            // AfeClass
  uint8_t power;          // PowerClass
  uint8_t buffers;        // BufferClass
  uint8_t tempc;          // TempClass
  uint8_t drift;          // DriftClass
  uint8_t adc;            // AdcClass
  uint8_t mounted;        // 1 = физически смонтирован (E-03)
  // Iвх аналогового каскада, измеренный резистором 1 ГОм. NAN = не измерен.
  // Не декоративное поле: пока NAN, класс AFE_4502C_MEASURED запрещён.
  float   measuredIbA;
  // Сопротивление источника сигнала (электрода), Ом. Берётся из паспорта
  // электрода. Нужно, чтобы поймать несовместимость каскада и датчика:
  // AD620 на платиновом ОВП-электроде (1 Ом) безупречен, он же на стеклянном
  // (500 МОм) неработоспособен. Без этого поля обе ситуации выглядят одинаково.
  float   sourceOhm;
};

#define GATE_MAX_CH 16
static ChannelProfile gateTable[GATE_MAX_CH];
static uint8_t        gateCount = 0;

static void gateReset() { memset(gateTable, 0, sizeof(gateTable)); gateCount = 0; }

static uint8_t gateIndexOf(const char* key) {
  if (!key) return GATE_MAX_CH;
  for (uint8_t i = 0; i < gateCount; i++)
    if (strncmp(gateTable[i].key, key, sizeof(gateTable[i].key)) == 0) return i;
  return GATE_MAX_CH;
}

// ---------------------------------------------------------------------------
// ПРЕДУСТАНОВКИ P1..P4. Заполняют семь полей разом — но каждое поле потом
// можно переопределить по отдельности (смешанный набор).
// ---------------------------------------------------------------------------
enum ProfilePreset : uint8_t { PRF_MIN = 0, PRF_NORMAL, PRF_OPTIMAL, PRF_MAX, PRF_COUNT };

static const char* PROFILE_NAME[PRF_COUNT] = {
  "P1 минимальный", "P2 нормальный", "P3 оптимальный", "P4 избыточный"
};

struct PresetRow { uint8_t glass, afe, power, buffers, tempc, drift, adc; };

static const PresetRow PRESET[PRF_COUNT] = {
  // P1: то, что уже лежит на столе. Ничего не куплено.
  { GL_NA_12,       AFE_4502C_UNKNOWN,    PWR_B0505_RAW,     BUF_HOUSE,   TC_NONE,      DR_WEEKLY,      ADC_1115_FSR6  },
  // P2: куплено литиевое стекло, измерен Iвх, поставлен LDO, взяты ГСО.
  { GL_LI_14,       AFE_4502C_MEASURED,   PWR_LDO,           BUF_GSO2,    TC_DS18B20,   DR_DAILY,       ADC_1115_FSR6  },
  // P3: низкощелочное стекло, свой буфер на LMC662, ИОН, дифф. включение.
  { GL_LOWNA,       AFE_BUF_LMC662,       PWR_REF_LM4040,    BUF_GSO1,    TC_DS18B20,   DR_TWICE_SHIFT, ADC_1115_FSR05 },
  // P4: всё лучшее + поправка по ИСЭ + арбитраж прибором.
  { GL_LOWNA_CORR,  AFE_BUF_FEMTO,        PWR_REF_PRECISION, BUF_GSO1_5PT,TC_BATH_PREC, DR_PER_RUN,     ADC_1220_24BIT },
};

/** Регистрация канала с предустановкой. Повторный вызов не создаёт дубликат
 *  и НЕ затирает уже настроенный профиль: канал мог быть донастроен вручную. */
static uint8_t gateRegister(const char* key, uint8_t medium, uint8_t preset) {
  uint8_t i = gateIndexOf(key);
  if (i < GATE_MAX_CH) return i;
  if (gateCount >= GATE_MAX_CH) return GATE_MAX_CH;
  if (preset >= PRF_COUNT) preset = PRF_MIN;
  ChannelProfile& p = gateTable[gateCount];
  memset(&p, 0, sizeof(p));
  snprintf(p.key, sizeof(p.key), "%s", key);
  p.medium = medium;
  const PresetRow& r = PRESET[preset];
  p.glass = r.glass; p.afe = r.afe; p.power = r.power;
  p.buffers = r.buffers; p.tempc = r.tempc; p.drift = r.drift; p.adc = r.adc;
  p.mounted = 0;
  p.measuredIbA = NAN;
  // По умолчанию предполагается ВЫСОКООМНЫЙ источник. Это осознанно
  // пессимистичный выбор: если сопротивление не задано, лучше запретить
  // AD620 напрямую, чем молча разрешить неработающую комбинацию.
  p.sourceOhm = 500e6f;
  return gateCount++;
}

/** Сопротивление источника из паспорта электрода. */
static bool gateSetSourceOhm(const char* key, float ohm) {
  uint8_t i = gateIndexOf(key);
  if (i >= gateCount) return false;
  if (!isfinite(ohm) || ohm < 0.0f) return false;
  gateTable[i].sourceOhm = ohm;
  return true;
}

/**
 * Совместим ли выбранный каскад с источником этого канала.
 *
 * ПОЧЕМУ ОТДЕЛЬНАЯ ПРОВЕРКА, А НЕ ПРОСТО БОЛЬШОЕ ЧИСЛО В БЮДЖЕТЕ.
 * Большое u в таблице говорит «неточно». Здесь ситуация другая: AD620 на
 * стеклянном электроде даёт уход 0.7 pH на каждый градус, то есть показание
 * уплывает быстрее, чем идёт опыт. Это отказ, а не потеря точности, и
 * сообщать о нём надо отдельной формулировкой.
 */
static bool gateAfeMatchesSource(const char* key, char* why, size_t wn) {
  uint8_t i = gateIndexOf(key);
  if (i >= gateCount) { if (why && wn) snprintf(why, wn, "канал не найден"); return false; }
  const ChannelProfile& p = gateTable[i];
  if (afeNeedsLowImpedance(p.afe) && p.sourceOhm > AFE_LOWZ_LIMIT_OHM) {
    if (why && wn)
      snprintf(why, wn, "AD620 напрямую требует источник < %.0f кОм, а здесь %.0f МОм",
               (double)(AFE_LOWZ_LIMIT_OHM / 1000.0f), (double)(p.sourceOhm / 1e6f));
    return false;
  }
  if (why && wn) snprintf(why, wn, "каскад согласован с источником");
  return true;
}

/** Внесение измеренного входного тока. Возвращает false, если значение
 *  невозможно физически — тогда измерение проведено неверно, и принимать
 *  его нельзя (иначе паспорт канала окажется красивее реальности). */
static bool gateSetMeasuredIb(const char* key, float ibAmp) {
  uint8_t i = gateIndexOf(key);
  if (i >= gateCount) return false;
  if (!isfinite(ibAmp) || ibAmp < 0.0f || ibAmp > 1e-3f) return false;
  gateTable[i].measuredIbA = ibAmp;
  return true;
}

/** Повышение класса каскада до AFE_4502C_MEASURED разрешено только после
 *  фактического измерения тока и только если ток действительно мал.
 *  Порог 10 пА взят из таблицы AFE_U: именно для него посчитан вклад. */
static bool gatePromoteAfeMeasured(const char* key) {
  uint8_t i = gateIndexOf(key);
  if (i >= gateCount) return false;
  float ib = gateTable[i].measuredIbA;
  if (!isfinite(ib)) return false;          // не измерено — нельзя улучшать
  if (ib > 10e-12f) return false;           // измерено и оказалось хуже
  gateTable[i].afe = AFE_4502C_MEASURED;
  return true;
}

// ---------------------------------------------------------------------------
// РАСЧЁТ НЕОПРЕДЕЛЁННОСТИ КАНАЛА
// ---------------------------------------------------------------------------

/** Суммарная стандартная неопределённость канала, pH. NAN, если канал
 *  не смонтирован — «нет данных» не то же самое, что «ноль» (E-02). */
static float gateChannelU(uint8_t idx) {
  if (idx >= gateCount) return NAN;
  const ChannelProfile& p = gateTable[idx];
  if (!p.mounted) return NAN;
  const float* glassTab = (p.medium == MED_CATHOLYTE) ? GL_U_CATHOLYTE : GL_U_ANOLYTE;
  float u[7] = {
    glassTab[p.glass < GL_COUNT ? p.glass : 0],
    afeContribution(p.afe, p.sourceOhm),   // с поправкой на реальный источник
    PWR_U   [p.power   < PWR_COUNT ? p.power   : 0],
    BUF_U   [p.buffers < BUF_COUNT ? p.buffers : 0],
    TC_U    [p.tempc   < TC_COUNT  ? p.tempc   : 0],
    DR_U    [p.drift   < DR_COUNT  ? p.drift   : 0],
    ADC_U   [p.adc     < ADC_COUNT ? p.adc     : 0],
  };
  float s = 0.0f;
  for (uint8_t i = 0; i < 7; i++) s += u[i] * u[i];
  return sqrtf(s);
}

/** Расширенная неопределённость, k = 2. Именно она печатается в паспорте
 *  канала и сравнивается с требованиями опытов. */
static float gateChannelExpandedU(const char* key) {
  float u = gateChannelU(gateIndexOf(key));
  return isfinite(u) ? 2.0f * u : NAN;
}

/** Пересчёт U в относительную неопределённость концентрации, %.
 *  Величина логарифмическая: c = 10^(pH-14), поэтому 10^U - 1.
 *  Это ключевое число для решения «годится метод или нет»: U = 0.05 pH
 *  выглядит прилично, а по концентрации это 12 %. */
static float gateConcentrationErrPct(float expandedU) {
  if (!isfinite(expandedU)) return NAN;
  return (powf(10.0f, expandedU) - 1.0f) * 100.0f;
}

// ---------------------------------------------------------------------------
// ДОПУСК ОПЫТОВ
// ---------------------------------------------------------------------------

// Опыты упорядочены по возрастанию требований к точности.
enum ExperimentId : uint8_t {
  EXP_DEMO = 0,        // качественная демонстрация электролиза
  EXP_REGIME,          // контроль режима, работа блокировок, тренды
  EXP_BALANCE,         // материальный баланс по анолиту
  EXP_KINETICS,        // кинетика: pH(t), воспроизводимость серии
  EXP_YIELD_10,        // выход по току с погрешностью <= 10 %
  EXP_YIELD_5,         // выход по току <= 5 %, пригодно для аттестации МВИ
  EXP_COUNT
};

struct ExperimentReq {
  const char* name;
  float       maxU;          // предельная U(k=2) ведущего канала, pH
  const char* leadChannel;   // канал, определяющий результат
  bool        needsFlow;     // нужен ли расход (баланс без него не считается)
  bool        needsTemp;
  bool        needsCurrent;  // нужен ли контроль тока БП
};

static const ExperimentReq EXPERIMENTS[EXP_COUNT] = {
  { "демонстрация электролиза",            1.000f, "ph_cath_out",  false, false, false },
  { "контроль режима и блокировки",        0.300f, "ph_cath_out",  false, true,  false },
  { "материальный баланс по анолиту",      0.100f, "ph_anode_out", true,  true,  true  },
  { "кинетика pH(t), воспроизводимость",   0.050f, "ph_cath_out",  true,  true,  true  },
  { "выход по току, погрешность <= 10 %",  0.041f, "ph_cath_out",  true,  true,  true  },
  { "выход по току, погрешность <= 5 %",   0.021f, "ph_cath_out",  true,  true,  true  },
};

enum GateVerdict : uint8_t { GATE_ALLOW = 0, GATE_ALLOW_WARN, GATE_DENY };

struct GateResult {
  uint8_t verdict;
  float   channelU;      // фактическая U ведущего канала
  float   requiredU;
  char    reason[128];   // 96 не хватало: сообщение про AD620 обрезалось посреди UTF-8
};

/** Наличие вспомогательных средств измерений. Заполняется маской каналов
 *  от узла (E-03), а не константой. */
struct GateEquip { bool hasFlow = false; bool hasTemp = false; bool hasCurrent = false; };
static GateEquip gateEquip;

/**
 * Решение о допуске опыта.
 *
 * ПОЧЕМУ ТРИ ИСХОДА, А НЕ ДВА. Промежуточный GATE_ALLOW_WARN нужен для случая
 * «точности хватает впритык»: запретить нельзя (работа встанет), молча
 * разрешить тоже нельзя (результат уйдёт в отчёт без оговорки). Порог запаса
 * принят 1.25 — при меньшем запасе любая мелочь (замена буфера, уход
 * температуры) выведет канал за требование прямо по ходу опыта.
 */
static GateResult gateCheckExperiment(uint8_t exp) {
  GateResult r; memset(&r, 0, sizeof(r));
  r.verdict = GATE_DENY; r.channelU = NAN; r.requiredU = NAN;

  if (exp >= EXP_COUNT) { snprintf(r.reason, sizeof(r.reason), "неизвестный опыт"); return r; }
  const ExperimentReq& e = EXPERIMENTS[exp];
  r.requiredU = e.maxU;

  uint8_t i = gateIndexOf(e.leadChannel);
  if (i >= gateCount) {
    snprintf(r.reason, sizeof(r.reason), "канал %s не зарегистрирован", e.leadChannel);
    return r;
  }
  if (!gateTable[i].mounted) {
    snprintf(r.reason, sizeof(r.reason), "канал %s не смонтирован", e.leadChannel);
    return r;
  }

  float u = 2.0f * gateChannelU(i);
  r.channelU = u;
  if (!isfinite(u)) {
    snprintf(r.reason, sizeof(r.reason), "профиль канала %s не задан", e.leadChannel);
    return r;
  }

  // Несовместимость каскада и источника проверяется ДО точности: канал с
  // AD620 на стеклянном электроде не «менее точен», он неработоспособен.
  // Проверка стоит здесь, а не в бюджете, чтобы оператор получил внятную
  // причину, а не большое число без объяснения.
  {
    char why[80];
    if (!gateAfeMatchesSource(e.leadChannel, why, sizeof(why))) {
      snprintf(r.reason, sizeof(r.reason), "%s", why);
      return r;
    }
  }

  // Вспомогательные средства проверяются ДО точности: без расхода баланс
  // не посчитать даже идеальным электродом. Отсутствие важнее качества.
  if (e.needsFlow && !gateEquip.hasFlow) {
    snprintf(r.reason, sizeof(r.reason), "нет расходомера, баланс не рассчитывается");
    return r;
  }
  if (e.needsTemp && !gateEquip.hasTemp) {
    snprintf(r.reason, sizeof(r.reason), "нет термометра, компенсация невозможна");
    return r;
  }
  if (e.needsCurrent && !gateEquip.hasCurrent) {
    snprintf(r.reason, sizeof(r.reason), "нет контроля тока БП, заряд неизвестен");
    return r;
  }

  if (u > e.maxU) {
    snprintf(r.reason, sizeof(r.reason),
             "U=%.3f pH при требуемых %.3f (концентрация +-%.0f%%)",
             (double)u, (double)e.maxU, (double)gateConcentrationErrPct(u));
    return r;
  }
  if (u > e.maxU / 1.25f) {
    r.verdict = GATE_ALLOW_WARN;
    snprintf(r.reason, sizeof(r.reason),
             "запас менее 25%%: U=%.3f при пределе %.3f", (double)u, (double)e.maxU);
    return r;
  }
  r.verdict = GATE_ALLOW;
  snprintf(r.reason, sizeof(r.reason), "U=%.3f pH, предел %.3f", (double)u, (double)e.maxU);
  return r;
}

/** Самый требовательный из разрешённых опытов. Показывается на главном
 *  экране как одна строка: «стенд пригоден до <название>». */
static int8_t gateHighestAllowed() {
  int8_t best = -1;
  for (uint8_t e = 0; e < EXP_COUNT; e++)
    if (gateCheckExperiment(e).verdict != GATE_DENY) best = (int8_t)e;
  return best;
}

/**
 * Наибольший вклад в бюджет канала — что менять первым.
 * Смысл: порядок закупок должен определяться расчётом, а не ценой позиции.
 * Расчёт показал неочевидное — в минимальном профиле замена стекла даёт
 * выигрыш 1.26 pH, а замена АЦП не даёт ничего.
 */
static const char* gateWorstContributor(const char* key, float* uOut) {
  uint8_t i = gateIndexOf(key);
  if (i >= gateCount) { if (uOut) *uOut = NAN; return "канал не найден"; }
  const ChannelProfile& p = gateTable[i];
  const float* glassTab = (p.medium == MED_CATHOLYTE) ? GL_U_CATHOLYTE : GL_U_ANOLYTE;
  struct { const char* n; float u; } c[7] = {
    { "стекло электрода",  glassTab[p.glass] },
    { "аналоговый каскад", afeContribution(p.afe, p.sourceOhm) },
    { "питание и опора",   PWR_U[p.power]    },
    { "стандартные образцы", BUF_U[p.buffers] },
    { "температура",       TC_U[p.tempc]     },
    { "периодичность градуировки", DR_U[p.drift] },
    { "АЦП",               ADC_U[p.adc]      },
  };
  uint8_t w = 0;
  for (uint8_t k = 1; k < 7; k++) if (c[k].u > c[w].u) w = k;
  if (uOut) *uOut = c[w].u;
  return c[w].n;
}
