"""data/registers.json и data/dep_commands.json -> t4_registers.h, t4_cmds.h и command_codes.py."""

import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "components" / "nice_t4"
GROUPS = [
    (4, "Reg", "блок управления (DEVICE 04)"),
    (0, "StdReg", "общее устройство (DEVICE 00)"),
    (0x0A, "RadioReg", "приёмник (DEVICE 0A)"),
    (0x11, "PsuReg", "блок питания (DEVICE 11)"),
]
HEADER = (
    "// Файл создан tools/gen_registers.py, вручную не править.\n"
    "#pragma once\n"
    "#include <stdint.h>\n\n"
    "namespace esphome {\n"
    "namespace nice_t4 {\n\n"
)
FOOTER = "}  // namespace nice_t4\n}  // namespace esphome\n"


def ident(name):
    name = re.sub(r"[^A-Za-z0-9_]", "_", name).upper()
    return name if re.match(r"[A-Z]", name) else "X_" + name


def load(name):
    return json.loads((ROOT / "data" / name).read_text(encoding="utf-8"))


def write_registers(regs):
    text = HEADER
    for device, enum_name, comment in GROUPS:
        rows = sorted(
            (r for r in regs if r["device"] == device), key=lambda r: r["code"]
        )
        seen = set()
        codes = set()
        text += f"// {comment}, {len(rows)} регистров\nenum class {enum_name} : uint8_t {{\n"
        for r in rows:
            name = ident(r["const"])
            if name in seen or r["code"] in codes:
                raise ValueError(f"повтор в {enum_name}: {name}")
            seen.add(name)
            codes.add(r["code"])
            text += f"  {name} = 0x{r['code']:02X},\n"
        text += "};\n\n"
    (OUT / "t4_registers.h").write_text(text + FOOTER, encoding="utf-8")


def write_commands(dep):
    text = (
        HEADER
        + f"// Команды DEP (T4ActionCode), {len(dep)} команд\nenum class DepCmd : uint8_t {{\n"
    )
    seen = set()
    for r in sorted(dep, key=lambda r: r["cmd"]):
        name = ident(r["const"])
        if name in seen:
            raise ValueError(f"повтор в DepCmd: {name}")
        seen.add(name)
        text += f"  {name} = 0x{r['cmd']:02X},\n"
    (OUT / "t4_cmds.h").write_text(text + "};\n\n" + FOOTER, encoding="utf-8")


def write_command_names(dep):
    """command_codes.py: имена команд DEP для yaml (button.command)."""
    names = {}
    for r in sorted(dep, key=lambda r: r["cmd"]):
        name = re.sub(r"^CTRL_", "", r["const"]).lower()
        if name in names:
            raise ValueError(f"повтор имени команды: {name}")
        names[name] = r["cmd"]
    body = (
        "# Файл создан tools/gen_registers.py, вручную не править.\nDEP_COMMANDS = {\n"
    )
    body += (
        "".join(f'    "{name}": 0x{code:02X},\n' for name, code in names.items())
        + "}\n"
    )
    (OUT / "command_codes.py").write_text(body, encoding="utf-8")


def main():
    dep = load("dep_commands.json")
    write_registers(load("registers.json"))
    write_commands(dep)
    write_command_names(dep)
    print("generated t4_registers.h, t4_cmds.h, command_codes.py")


if __name__ == "__main__":
    main()
