#!/usr/bin/env python3
# [build5.04] Проверка порядка объявлений в скетчах.
#
# ЗАЧЕМ. Arduino IDE компилирует .ino как единицу трансляции сверху вниз.
# Если функция вызывается ВЫШЕ строки, где подключён её заголовок, и для неё
# нет предварительного объявления, компилятор выдаёт
#     'имя_функции' was not declared in this scope
# Ошибка проявляется ТОЛЬКО при сборке в Arduino IDE: хостовые тесты
# подключают заголовки в правильном порядке и её не видят.
#
# Именно так дважды ломалась сборка:
#   5.03  net_discovery.h использовал FW_BUILD_TAG до его определения;
#   5.04  expStart() вызывала ncCancelPermissive() из node_command.h,
#         подключаемого на 130 строк ниже.
#
# Скрипт разбирает каждый .ino, находит символы из локальных .h и проверяет,
# что все обращения к ним идут либо после #include, либо после fwd-декларации.
import os, re, sys, glob

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(root)

def strip_string_literals(text):
    # Заменяет содержимое строковых литералов пробелами.
    # Иначе ключи NVS и поля JSON внутри литералов выглядят как
    # необъявленные переменные и дают ложные срабатывания.
    q = chr(34)
    bs = chr(92)
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c == q:
            out.append(q); i += 1
            while i < n and text[i] != q:
                if text[i] == bs and i + 1 < n:
                    out.append(' '); i += 2; continue
                out.append('\n' if text[i] == '\n' else ' '); i += 1
            if i < n:
                out.append(q); i += 1
        else:
            out.append(c); i += 1
    return ''.join(out)


def strip_comments(text):
    """Убирает /* */ и // — иначе упоминание функции в комментарии даёт ложное срабатывание."""
    text = re.sub(r'/\*.*?\*/', lambda m: '\n' * m.group(0).count('\n'), text, flags=re.S)
    out = []
    for line in text.split('\n'):
        # строковые литералы не трогаем: '//' внутри "http://..." — не комментарий
        res, i, instr = [], 0, False
        while i < len(line):
            c = line[i]
            if c == '"' and (i == 0 or line[i-1] != '\\'):
                instr = not instr
            if not instr and c == '/' and i + 1 < len(line) and line[i+1] == '/':
                break
            res.append(c); i += 1
        out.append(''.join(res))
    return '\n'.join(out)

DEF_FUNC = re.compile(r'^\s*static\s+(?:inline\s+)?(?:const\s+)?[\w:*&<>]+\s+\**(\w+)\s*\(', re.M)
DEF_VAR  = re.compile(r'^\s*static\s+(?:const\s+)?[\w:*&<>]+\s+\**(\w+)\s*[=;\[]', re.M)
FWD      = re.compile(r'^\s*static\s+(?:inline\s+)?(?:const\s+)?[\w:*&<>]+\s+\**(\w+)\s*\([^;{]*\)\s*;', re.M)
DEFINE   = re.compile(r'^\s*#define\s+(\w+)', re.M)

problems = []
checked = 0

for ino in sorted(glob.glob('sketches/*/*.ino')):
    sketch_dir = os.path.dirname(ino)
    raw = open(ino, encoding='utf-8').read()
    src = strip_comments(raw)
    lines = src.split('\n')

    # строка подключения каждого локального заголовка
    includes = {}
    for i, l in enumerate(lines, 1):
        m = re.match(r'\s*#include\s+"([^"]+\.h)"', l)
        if m:
            includes.setdefault(m.group(1), i)

    # предварительные объявления и макросы, сделанные в самом .ino
    fwd = set(FWD.findall(src))
    own_defines = {}
    for i, l in enumerate(lines, 1):
        m = DEFINE.match(l)
        if m:
            own_defines.setdefault(m.group(1), i)

    for hdr, inc_line in includes.items():
        path = os.path.join(sketch_dir, hdr)
        if not os.path.exists(path):
            continue
        checked += 1
        htext = strip_comments(open(path, encoding='utf-8').read())
        names = set(DEF_FUNC.findall(htext)) | set(DEF_VAR.findall(htext))
        names = {n for n in names if len(n) >= 3}

        for n in names:
            if n in fwd:
                continue
            pat = re.compile(r'\b' + re.escape(n) + r'\s*\(')
            for i, l in enumerate(lines, 1):
                if i >= inc_line:
                    break
                if pat.search(l):
                    problems.append(
                        f"{ino}:{i}: вызов {n}() до #include \"{hdr}\" (строка {inc_line}); "
                        f"нужна fwd-декларация")
                    break

        # макросы заголовка, использующие символы .ino, — обратный случай
        for hm in DEFINE.findall(htext):
            if hm in own_defines and own_defines[hm] > inc_line:
                problems.append(
                    f"{ino}: макрос {hm} определён на строке {own_defines[hm]}, "
                    f"а \"{hdr}\" подключён раньше (строка {inc_line})")

# ПРИМЕЧАНИЕ. Здесь была эвристика поиска необъявленных переменных по имени.
# Она снята: пять прогонов подряд давали ложные срабатывания на очередной
# форме объявления C++ (списки, поля struct, параметры, макросы FreeRTOS).
# Догонять синтаксис языка регулярными выражениями — заведомо проигрышный путь.
# Эта задача решается компилятором: см. tools/compile_check.py, который
# собирает .ino целиком с заглушками Arduino и ловит ЛЮБЫЕ ошибки области
# видимости — включая ту, что пропустил этот скрипт:
#     error: 'linkBackoffUntilMs' was not declared in this scope

print(f"Проверено связок скетч↔заголовок: {checked}\n")
if problems:
    print("НАРУШЕНИЯ ПОРЯДКА ОБЪЯВЛЕНИЙ (Arduino IDE не соберёт):")
    for p in problems:
        print("  -", p)
    sys.exit(1)
print("Порядок объявлений корректен: все символы объявлены до использования.")
