#!/usr/bin/env python3
# [build5.08] Проверка скетча УЗЛА настоящей компиляцией (без Arduino IDE).
#
# ЗАЧЕМ. Отказ сборки 5.07:
#     error: 'linkBackoffUntilMs' was not declared in this scope
# переменная использовалась в loop(), но её объявление не вставилось при
# автоматической правке. Ни один статический скрипт этого не поймал:
#   - order_check.py искал вызовы функций до #include;
#   - эвристика поиска необъявленных имён давала ложные срабатывания на
#     каждой новой форме синтаксиса C++ и была снята.
#
# Единственный надёжный детектор ошибок области видимости — компилятор.
# Здесь .ino узла собирается g++ с заглушками Arduino: полноценной прошивки
# не получается (нет железа), но ВСЕ ошибки вида "was not declared in this
# scope" всплывают именно так, как в Arduino IDE.
#
# Скетч ГЛАВНОГО так не проверяется: он тянет LVGL, ESP32_Display_Panel и
# EspUsbHost, заглушки для которых сопоставимы по объёму с самими библиотеками.
# Для него остаётся order_check.py + сборка в IDE.
import os, re, sys, subprocess, tempfile, glob

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(root)

# ВЫБОР СКЕТЧА. Раньше маска была build6_node_*, и стенд аттестации каскада
# (build6_afe_probe) под неё не попадал: его ошибки области видимости всплыли
# бы только в Arduino IDE — ровно тот отказ, ради предотвращения которого
# скрипт написан. Теперь берутся все скетчи; конкретный задаётся аргументом,
# а без аргумента скрипт перезапускает сам себя по очереди для каждого.
_all = sorted(glob.glob('sketches/*/*.ino'))
if not _all:
    print("Скетчи Build 6 не найдены"); sys.exit(1)
if len(sys.argv) > 1:
    ino = sys.argv[1]
else:
    _bad = 0
    for _s in _all:
        print("=" * 62)
        if subprocess.run([sys.executable, __file__, _s]).returncode != 0:
            _bad += 1
    print("=" * 62)
    print(f"Проверено скетчей: {len(_all)}, с ошибками: {_bad}")
    sys.exit(1 if _bad else 0)
sketch_dir = os.path.dirname(ino)
src = open(ino, encoding='utf-8').read()

# Выбрасываем include внешних библиотек — их заменит заглушка.
src = re.sub(r'^\s*#include\s+<[^>]+>\s*$', '', src, flags=re.M)

# ---------------------------------------------------------------------------
# КЛЮЧЕВОЙ МОМЕНТ: эмуляция препроцессора Arduino IDE.
#
# IDE перед компиляцией САМА генерирует прототипы всех функций .ino и
# вставляет их в начало файла. Поэтому функцию можно вызывать выше её
# определения — и это НЕ ошибка (i2cPresent, adsReadVolts так и написаны).
#
# Но прототипы генерируются ТОЛЬКО для функций. Для переменных — нет.
# Отсюда и разница, породившая отказ сборки 5.07:
#     'linkBackoffUntilMs' was not declared in this scope   <- переменная
# при том, что вызовы функций до определения проходят молча.
#
# Без этой эмуляции проверка утонула бы в ложных срабатываниях на функциях
# и не показала бы настоящую ошибку.
# ---------------------------------------------------------------------------
PROTO = re.compile(
    r'^(static\s+(?:inline\s+)?(?:const\s+)?'
    r'(?:unsigned\s+|signed\s+)?[A-Za-z_][\w:]*\s*[*&]?\s*'
    r'[A-Za-z_]\w*\s*\([^;{]*\))\s*\{', re.M)
def _strip_defaults(sig):
    # 'void f(int a, uint8_t d = 2)' -> 'void f(int a, uint8_t d)'
    # Значение по умолчанию можно указать лишь один раз; прототип его
    # дублировать не должен, иначе -fpermissive ругается не по делу.
    head, _, rest = sig.partition('(')
    args, _, _tail = rest.rpartition(')')
    parts, depth, cur = [], 0, ''
    for ch in args:
        if ch in '(<[': depth += 1
        if ch in ')>]': depth -= 1
        if ch == ',' and depth == 0:
            parts.append(cur); cur = ''
        else:
            cur += ch
    parts.append(cur)
    clean = [p.split('=')[0].rstrip() for p in parts]
    return head + '(' + ', '.join(clean) + ')'

# Arduino IDE вставляет прототипы ПОСЛЕ включения заголовков скетча,
# поэтому типы из них уже известны. Наш эмулятор ставит прототипы в начало
# файла — до определения типов. Чтобы не создавать ложных ошибок, пропускаем
# сигнатуры, где встречаются типы, объявленные в самих .h скетча.
_local_types = set()
for _h in glob.glob(os.path.join(sketch_dir, '*.h')):
    _ht = open(_h, encoding='utf-8').read()
    _local_types |= set(re.findall(r'^\s*(?:struct|enum|class)\s+(\w+)', _ht, re.M))

def _uses_local_type(sig):
    return any(re.search(r'\b' + re.escape(t) + r'\b', sig) for t in _local_types)

protos = ';\n'.join(_strip_defaults(m.group(1)) for m in PROTO.finditer(src)
                     if not _uses_local_type(m.group(1)))
if protos:
    protos += ';\n'

stub = open(os.path.join('tests', 'host', 'node_stub.h'), encoding='utf-8').read()

with tempfile.TemporaryDirectory() as td:
    # Заголовки, которые скетч и его .h включают по имени: пустышки,
    # всё нужное уже определено в node_stub.h выше по тексту.
    os.makedirs(os.path.join(td, 'freertos'), exist_ok=True)
    for h in ('Arduino.h', 'Wire.h', 'WiFi.h', 'WebServer.h', 'HTTPClient.h',
              'Preferences.h', 'ArduinoJson.h', 'ESPmDNS.h', 'WiFiUdp.h',
              'SPI.h', 'OneWire.h', 'DallasTemperature.h',
              'Adafruit_GFX.h', 'Adafruit_ST7735.h', 'esp_random.h',
              'esp_heap_caps.h', 'EspUsbHost.h', 'freertos/FreeRTOS.h', 'freertos/task.h',
              'freertos/queue.h'):
        open(os.path.join(td, h), 'w').close()
    cpp = os.path.join(td, 'node.cpp')
    with open(cpp, 'w', encoding='utf-8') as f:
        f.write(stub)
        f.write(protos)                       # как это делает Arduino IDE
        f.write('\n#line 1 "%s"\n' % ino.replace('\\', '/'))
        f.write(src)
    r = subprocess.run(
        ['g++', '-std=c++17', '-fsyntax-only', '-I', sketch_dir, '-I', td, cpp],
        capture_output=True, text=True)

scope_errors = [l for l in r.stderr.split('\n') if 'was not declared in this scope' in l]

print(f"Компиляция: {os.path.basename(ino)}\n")
if scope_errors:
    print("ОШИБКИ ОБЛАСТИ ВИДИМОСТИ (Arduino IDE не соберёт):")
    for l in scope_errors:
        print("  -", l.strip())
    sys.exit(1)

if r.returncode != 0:
    # Прочие ошибки — как правило неполнота заглушки, а не дефект скетча.
    others = [l for l in r.stderr.split('\n') if ' error: ' in l][:5]
    print("Ошибок области видимости нет.")
    if others:
        print("\nПрочие сообщения (вероятно, неполнота заглушки, не дефект скетча):")
        for l in others:
            print("  ", l.strip())
    sys.exit(0)

print("Ошибок области видимости нет; скетч компилируется.")
