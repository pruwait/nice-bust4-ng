"""tests/vectors.json -> tests/test_vectors.h (проверенные кадры для тестов кодека)."""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def escape(text):
    return text.replace("\\", "\\\\").replace('"', '\\"')


def main():
    vectors = json.loads((ROOT / "tests" / "vectors.json").read_text(encoding="utf-8"))
    lines = [
        "// Файл создан tools/gen_test_vectors.py, вручную не править.",
        "#pragma once",
        "",
        "struct Vector { const char* section; const char* label; const char* hex; };",
        "static const Vector VECTORS[] = {",
    ]
    lines += [
        f'    {{"{escape(v["section"])}", "{escape(v["label"])}", "{v["hex"]}"}},'
        for v in vectors
    ]
    lines += ["};", f"static const unsigned VECTOR_COUNT = {len(vectors)};", ""]
    (ROOT / "tests" / "test_vectors.h").write_text("\n".join(lines), encoding="utf-8")
    print("generated test_vectors.h:", len(vectors))


if __name__ == "__main__":
    main()
