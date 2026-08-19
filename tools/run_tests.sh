#!/bin/bash
# Прогон всех хостовых тестов Build 6.
#
# ПОЧЕМУ ОТДЕЛЬНЫЙ СКРИПТ, А НЕ СТРОКА В ТЕРМИНАЛЕ.
# Прежний однострочник считал провалы через `grep -c FAIL`. Это дважды
# подводило:
#   1) при ошибке компиляции запускался ПРЕДЫДУЩИЙ бинарник, и тест
#      показывал «0 провалов» на непроверенном коде;
#   2) при аварийном завершении (SIGILL от неопределённого поведения)
#      вывод обрывался до появления [FAIL], и grep тоже давал 0.
# Оба случая выглядели как успех. Теперь код возврата проверяется явно.

cd "$(dirname "$0")/../tests/host" || exit 1
TESTS="netcore mux buffer link psu cal safety fiscal usb gate afe ampsel balance lifecycle archive"
TOTAL=0; FAILED=0; BROKEN=0

for t in $TESTS; do
  if ! g++ -std=c++17 -O0 -o "/tmp/t_$t" "test_$t.cpp" 2>"/tmp/ce_$t"; then
    printf "  %-9s   —  НЕ КОМПИЛИРУЕТСЯ\n" "$t"
    head -3 "/tmp/ce_$t" | sed 's/^/            /'
    BROKEN=$((BROKEN+1)); continue
  fi
  "/tmp/t_$t" >"/tmp/o_$t" 2>&1; rc=$?
  p=$(grep -c '\[PASS\]' "/tmp/o_$t" || true); p=${p:-0}
  f=$(grep -c '\[FAIL\]' "/tmp/o_$t" || true); f=${f:-0}
  TOTAL=$((TOTAL+p)); FAILED=$((FAILED+f))
  if [ $rc -ne 0 ] && [ "$f" -eq 0 ]; then
    printf "  %-9s %3d  АВАРИЙНОЕ ЗАВЕРШЕНИЕ (код %d)\n" "$t" "$p" "$rc"
    BROKEN=$((BROKEN+1))
  elif [ "$f" -ne 0 ]; then
    printf "  %-9s %3d  ПРОВАЛОВ %d\n" "$t" "$p" "$f"
  else
    printf "  %-9s %3d  OK\n" "$t" "$p"
  fi
done

echo "  ------------------------------"
printf "  ИТОГО %d проверок, провалов %d, сломано %d\n" "$TOTAL" "$FAILED" "$BROKEN"
[ "$FAILED" -eq 0 ] && [ "$BROKEN" -eq 0 ]
