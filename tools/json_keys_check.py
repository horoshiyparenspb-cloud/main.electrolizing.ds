#!/usr/bin/env python3
# [build5.08] Поиск ДУБЛИРУЮЩИХСЯ ключей в JSON, который прошивки собирают
# конкатенацией строк.
#
# ЗАЧЕМ. Кадр телеметрии узла собирается как String += "\"key\":value".
# Компилятор такие ошибки не видит, а поведение парсера при двух одинаковых
# ключах НЕ ОПРЕДЕЛЕНО. Реальный дефект (5.06-5.07):
#     msg += ",\"backlog\":" + String(backlogCount);   // число
#     bp   = "{\"backlog\":true," + ...                // флаг досыла
# Главный читал число вместо флага, кадры досыла выглядели перезагрузкой узла,
# и лог засыпало ложными "node rebooted" — реальный ребут в нём терялся.
import re, sys, glob, os, collections

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(root)

# ключи вида \"name\": внутри строковых литералов C++
KEY = re.compile(r'\\"([a-z_][a-z0-9_]*)\\"\s*:')

problems = []
for src in sorted(glob.glob('sketches/*/*.ino') + glob.glob('firmware/*/*.h')):
    text = open(src, encoding='utf-8').read()
    # группируем по функции: дубликат опасен внутри ОДНОГО собираемого объекта
    for m in re.finditer(r'^static\s+\w[\w:*&<>\s]*?(\w+)\s*\([^;{]*\)\s*\{', text, re.M):
        name = m.group(1)
        start = m.end()
        depth, i = 1, start
        while i < len(text) and depth:
            if text[i] == '{': depth += 1
            elif text[i] == '}': depth -= 1
            i += 1
        body = text[start:i]
        if 'msg +=' not in body and 's +=' not in body and 'snprintf' not in body:
            continue
        # Ложные срабатывания, которые надо отсеять:
        #  1) if / else if / else — в кадр попадает РОВНО ОДНА ветка;
        #  2) тела лямбд (REST-обработчики внутри startWifi) — это РАЗНЫЕ
        #     ответы разных эндпоинтов, а не один объект.
        lines = body.split('\n')
        counts = collections.Counter()
        lambda_depth = 0
        for ln in lines:
            # грубый, но достаточный трекер вложенности лямбд
            if '[](){' in ln.replace(' ', '') or '[](){' in ln:
                lambda_depth += ln.count('{') - ln.count('}')
                continue
            if lambda_depth > 0:
                lambda_depth += ln.count('{') - ln.count('}')
                if lambda_depth < 0: lambda_depth = 0
                continue
            stripped = ln.strip()
            if stripped.startswith('else') or ' else ' in stripped:
                continue                      # альтернативная ветка
            for k in KEY.findall(ln):
                counts[k] += 1
        for k, n in counts.items():
            if n > 1:
                problems.append(f"{src}: функция {name}() формирует ключ \"{k}\" {n} раза")

# --- ВТОРАЯ ПРОВЕРКА: конфликт между функциями ---
# Первая версия скрипта искала дубликаты только ВНУТРИ одной функции и потому
# НЕ ПОЙМАЛА исходный дефект: "backlog":<число> формируется в
# buildTelemetryJson(), а "backlog":true подставляется в loop() при досыле —
# разные функции, один и тот же кадр. Проверено откатом правки.
# Поэтому отдельно ищем ключи, которые где-то шлются как ЧИСЛО/СТРОКА,
# а где-то как булев литерал: это и есть признак смыслового конфликта.
VAL = re.compile(r'\\"([a-z_][a-z0-9_]*)\\"\s*:\s*(\\"|true|false|\d|"\s*\+|\\\\)')
for src in sorted(glob.glob('sketches/*/*.ino')):
    text = open(src, encoding='utf-8').read()
    as_bool, as_other = set(), set()
    for m in re.finditer(r'\\"([a-z_][a-z0-9_]*)\\"\s*:\s*([^,}]{0,12})', text):
        k, v = m.group(1), m.group(2).strip()
        if v.startswith('true') or v.startswith('false'):
            as_bool.add(k)
        else:
            as_other.add(k)
    for k in sorted(as_bool & as_other):
        problems.append(
            f"{src}: ключ \"{k}\" шлётся и как булев флаг, и как значение "
            f"другого типа — при попадании в ОДИН кадр парсер выберет произвольно")

print(f"Проверено файлов: {len(glob.glob('sketches/*/*.ino') + glob.glob('firmware/*/*.h'))}\n")
if problems:
    print("ДУБЛИРУЮЩИЕСЯ КЛЮЧИ JSON (поведение парсера не определено):")
    for p in problems: print("  -", p)
    sys.exit(1)
print("Дублирующихся ключей не найдено.")
