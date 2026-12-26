"""Одноразовая миграция кода под стандарты ESPHome (developers.esphome.io/contributing/code).

Что делает:
  1. константы kName -> NAME (UPPER_SNAKE_CASE);
  2. typedef -> using;
  3. префикс this-> у полей и методов класса внутри его методов;
  4. final у классов сущностей (cover, button, text_sensor);
  5. DOMAIN в __init__.py;
  6. dump_config только со значениями конфигурации, без счётчиков и найденных данных;
  7. форматирование clang-format по .clang-format и ruff по ruff.toml из репозитория.

Запуск из корня репозитория: python tools/apply_esphome_style.py
Нужны clang-format и ruff (pip install clang-format==23.1.5 ruff==0.17.6). Повторный запуск безопасен.
"""

from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
COMP = ROOT / "components" / "nice_t4"
GENERATED = {"t4_registers.h", "t4_cmds.h"}
CODE_FILES = sorted(
    f for f in [*COMP.glob("*.h"), *COMP.glob("*.cpp")] if f.name not in GENERATED
)
TEST_FILES = sorted([*(ROOT / "tests").glob("*.cpp"), ROOT / "tests" / "test_util.h"])

# Поля структур без суффикса «_» и методы, которые вызываются внутри своих классов.
PUBLIC_FIELDS = {
    "Address": ["adr", "ept"],
    "Frame": ["to", "from", "proto", "msg_len", "msg"],
    "DmpResponse": ["run", "status"],
    "DepStatusView": ["d1", "d2"],
    "Capabilities": ["cmd_bits", "reg_bits", "ro_bits", "cmd_valid", "reg_valid"],
    "DeviceInfo": [
        "manufacturer",
        "product",
        "hardware",
        "firmware",
        "description",
        "step_result",
        "step_status",
    ],
}
METHODS = {
    "T4Rx": ["process", "drop_to_next_sync"],
    "T4Engine": ["on_frame", "start_tx", "finish"],
    "Discovery": ["enter", "try_submit", "fail", "finish", "mark", "target"],
    "NiceT4Hub": [
        "handle_event",
        "handle_status",
        "set_state",
        "poll_status",
        "log_capabilities",
        "log_diagnostics",
        "log_unknown_event",
        "effective_target",
    ],
    "NiceT4TextSensor": ["on_discovery"],
    "Capabilities": ["has_cmd", "has_reg", "is_readonly", "clear"],
}
MASK_PATTERN = re.compile(
    r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', re.DOTALL
)
PREPROCESSOR_PATTERN = re.compile(r"^[ \t]*#[^\n]*", re.MULTILINE)
ACCESS_PATTERN = re.compile(r"^(?:\s*(?:public|protected|private)\s*:)+")


def read(path):
    return path.read_text(encoding="utf-8")


def write(path, text):
    path.write_text(text, encoding="utf-8", newline="")


def camel_to_upper_snake(name):
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", name[1:]).upper()


def rename_constants():
    files = [*CODE_FILES, *TEST_FILES, ROOT / "tools" / "gen_test_vectors.py"]
    names = set()
    for f in files:
        names.update(re.findall(r"\bk[A-Z][A-Za-z0-9]*\b", read(f)))
    mapping = {n: camel_to_upper_snake(n) for n in names}
    for f in files:
        text = read(f)
        new = re.sub(r"\bk[A-Z][A-Za-z0-9]*\b", lambda m: mapping[m.group(0)], text)
        if new != text:
            write(f, new)
    return mapping


def typedefs_to_using():
    for f in CODE_FILES:
        text = read(f)
        new = re.sub(
            r"typedef (\w+) \(\*(\w+)\)\(([^;]*)\);", r"using \2 = \1 (*)(\3);", text
        )
        if new != text:
            write(f, new)


def mask(src):
    """Заменяет содержимое строк, символов и комментариев пробелами: длина и позиции не меняются."""
    return MASK_PATTERN.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), src)


def matching_brace(masked, start):
    depth = 0
    for j in range(start, len(masked)):
        if masked[j] == "{":
            depth += 1
        elif masked[j] == "}":
            depth -= 1
            if depth == 0:
                return j
    return len(masked) - 1


def classify(header):
    """Что открывает «{»: пространство имён, класс, функция или что-то, что нужно пропустить."""
    header = PREPROCESSOR_PATTERN.sub("", header)
    header = ACCESS_PATTERN.sub("", header.strip()).strip()
    if re.search(r"(?:^|\s)(?:namespace|extern)\b[^;(){}]*$", header):
        return "ns", ""
    if re.match(r"enum\b", header) or header.endswith("="):
        return "skip", ""
    cls = re.match(r"(?:class|struct|union)\s+(\w+)\b[^;(){}]*$", header)
    if cls:
        return "class", cls.group(1)
    if ")" in header:
        return "function", ""
    return "skip", ""


def find_bodies(masked):
    """Тела функций: список (начало, конец, имя класса или None)."""
    bodies = []
    stack = []
    pos = 0
    header_start = 0
    while pos < len(masked):
        ch = masked[pos]
        if ch == ";":
            header_start = pos + 1
        elif ch == "}":
            if stack:
                stack.pop()
            header_start = pos + 1
        elif ch == "{":
            header = masked[header_start:pos]
            kind, name = classify(header)
            if kind in ("ns", "class"):
                stack.append((kind, name))
                header_start = pos + 1
            else:
                end = matching_brace(masked, pos)
                if kind == "function":
                    owner = re.search(r"\b(\w+)::~?\w+\s*\(", header)
                    cls = (
                        owner.group(1)
                        if owner
                        else next((n for k, n in reversed(stack) if k == "class"), None)
                    )
                    bodies.append((pos + 1, end, cls))
                pos = end
                header_start = end + 1
        pos += 1
    return bodies


def this_prefix(path):
    src = read(path)
    masked = mask(src)
    underscore = set(re.findall(r"\b[a-z][a-z0-9]*(?:_[a-z0-9]+)*_\b", masked))
    edits = set()
    for start, end, cls in find_bodies(masked):
        if cls is None:
            continue
        body = masked[start:end]
        for name in underscore | set(PUBLIC_FIELDS.get(cls, [])):
            for m in re.finditer(rf"(?<![\w.>:~])\b{re.escape(name)}\b(?!\s*::)", body):
                edits.add(start + m.start())
        for name in METHODS.get(cls, []):
            for m in re.finditer(rf"(?<![\w.>:~])\b{re.escape(name)}(?=\s*\()", body):
                edits.add(start + m.start())
    for pos in sorted(edits, reverse=True):
        src = src[:pos] + "this->" + src[pos:]
    return src


def apply_this_prefix():
    for f in CODE_FILES:
        new = this_prefix(f)
        if new != read(f):
            write(f, new)


def final_classes():
    for name in ("NiceT4Cover", "NiceT4Button", "NiceT4TextSensor"):
        for f in COMP.glob("nice_t4_*.h"):
            text = read(f)
            new = re.sub(
                rf"class {name} (?!final)(: public)", rf"class {name} final \1", text
            )
            if new != text:
                write(f, new)


def add_domain():
    f = COMP / "__init__.py"
    text = read(f)
    if "DOMAIN =" not in text:
        write(
            f, text.replace("DEPENDENCIES = ", 'DOMAIN = "nice_t4"\nDEPENDENCIES = ', 1)
        )


def dump_config_values_only():
    f = COMP / "nice_t4_hub.cpp"
    text = read(f)
    new = re.sub(
        r"\n  const T4Rx::Stats &rx = (?:this->)?engine_\.rx_stats\(\);\n  ESP_LOGCONFIG.*?\n  \}\n\}\n",
        "\n}\n",
        text,
        count=1,
        flags=re.DOTALL,
    )
    if new != text:
        write(f, new)
    g = COMP / "uart_transport.h"
    t = read(g)
    t = t.replace('  static constexpr const char *TAG = "nice_t4.uart";\n', "")
    t = t.replace("ESP_LOGV(TAG, ", 'ESP_LOGV("nice_t4.uart", ')
    write(g, t)


def run_formatters():
    clang = shutil.which("clang-format")
    if clang is None:
        print(
            "clang-format не найден: pip install clang-format==23.1.5, затем запустите скрипт ещё раз"
        )
    else:
        files = [str(f) for f in [*CODE_FILES, *TEST_FILES]]
        subprocess.run([clang, "-i", "-style=file", *files], check=True, cwd=ROOT)
    ruff = shutil.which("ruff")
    if ruff is None:
        print(
            "ruff не найден: pip install ruff==0.17.6, затем запустите скрипт ещё раз"
        )
        return
    targets = [str(ROOT / "components"), str(ROOT / "tools")]
    subprocess.run(
        [ruff, "check", "--fix", "--config", "ruff.toml", *targets],
        check=False,
        cwd=ROOT,
    )
    subprocess.run(
        [ruff, "format", "--config", "ruff.toml", *targets], check=True, cwd=ROOT
    )


def main():
    mapping = rename_constants()
    print(f"константы переименованы: {len(mapping)}")
    subprocess.run(
        [sys.executable, str(ROOT / "tools" / "gen_test_vectors.py")],
        check=True,
        cwd=ROOT,
    )
    typedefs_to_using()
    dump_config_values_only()
    apply_this_prefix()
    final_classes()
    add_domain()
    run_formatters()
    print(
        "готово: проверьте сборку и тесты (make test, tools/check_esphome.sh, tools/lint.sh)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
