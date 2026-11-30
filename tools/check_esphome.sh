#!/bin/sh
# Проверка yaml-конфигураций и C++ компонента против настоящих заголовков ESPHome (host-платформа).
# Нужен установленный esphome (pip install esphome) и g++.
set -e
cd "$(dirname "$0")/.."
ESPHOME="${ESPHOME:-esphome}"

for f in esp32 esp8266; do
  $ESPHOME config tests/yaml/$f.yaml > /dev/null
  echo "config ok: $f"
done
for f in bad_text_type bad_uart bad_address bad_button; do
  if $ESPHOME config tests/yaml/$f.yaml > /dev/null 2>&1; then
    echo "ОШИБКА: tests/yaml/$f.yaml должен отвергаться"; exit 1
  fi
  echo "отвергнут как и должен: $f"
done

# Каждая платформа подключается отдельно: ESPHome копирует в сборку заголовки только загруженных компонентов,
# поэтому файл платформы без нужной защиты (#ifdef USE_...) ломает сборку, если платформа не используется.
SRC=tests/yaml/.esphome/build/gate/src
LOG=$(mktemp)
FAILED=0
for cfg in host_hub host_cover host_button host_text_sensor host_all; do
  rm -rf tests/yaml/.esphome
  $ESPHOME compile --only-generate tests/yaml/$cfg.yaml > /dev/null
  CFG_FAILED=0
  for f in $SRC/esphome/components/nice_t4/*.cpp $SRC/main.cpp; do
    g++ -std=gnu++20 -fsyntax-only -Wall -Wextra -DUSE_HOST -DESPHOME_LOG_LEVEL=5 \
        -I"$SRC" -I"$SRC/esphome/components" "$f" 2> "$LOG" || { cat "$LOG"; CFG_FAILED=1; }
    if grep -E "components/nice_t4/.*(warning|error)" "$LOG" > /dev/null; then cat "$LOG"; CFG_FAILED=1; fi
  done
  # Платформа должна реально скомпилироваться, а не быть молча исключена защитой #ifdef USE_...
  case $cfg in
    host_cover) UNIT=cover; SYM=NiceT4Cover ;;
    host_button) UNIT=button; SYM=NiceT4Button ;;
    host_text_sensor) UNIT=text_sensor; SYM=NiceT4TextSensor ;;
    *) UNIT=; SYM= ;;
  esac
  if [ -n "$UNIT" ]; then
    OBJ=$(mktemp)
    g++ -std=gnu++20 -c -DUSE_HOST -DESPHOME_LOG_LEVEL=5 -I"$SRC" -I"$SRC/esphome/components" \
        "$SRC/esphome/components/nice_t4/nice_t4_$UNIT.cpp" -o "$OBJ" 2> /dev/null
    if ! nm -C "$OBJ" | grep -q "$SYM"; then echo "ОШИБКА: $SYM не попал в сборку ($cfg)"; CFG_FAILED=1; fi
    rm -f "$OBJ"
  fi
  if [ "$CFG_FAILED" = 0 ]; then echo "синтаксис C++ ($cfg): ok"; else echo "ОШИБКА сборки: $cfg"; FAILED=1; fi
done
rm -f "$LOG"
exit $FAILED
