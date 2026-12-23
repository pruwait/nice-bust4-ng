#!/bin/sh
# Проверка стиля, как в ESPHome: clang-format и ruff (версии как у ESPHome):
#   pip install clang-format==23.1.5 ruff==0.17.6
set -e
cd "$(dirname "$0")/.."
FILES=$(ls components/nice_t4/*.h components/nice_t4/*.cpp tests/*.cpp tests/test_util.h | grep -v -e t4_registers.h -e t4_cmds.h)
# shellcheck disable=SC2086
clang-format --dry-run -Werror -style=file $FILES
ruff check --config ruff.toml components tools
ruff format --check --config ruff.toml components tools
echo "стиль: ok"
