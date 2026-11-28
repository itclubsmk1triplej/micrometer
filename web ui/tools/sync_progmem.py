#!/usr/bin/env python3
"""
Sinkronkan index.html, style.css, dan script.js ke dalam PROGMEM
pada SMART_HEIGHT_ESP8266.ino.

Cara pakai (opsional, setelah mengubah file web):
    python tools/sync_progmem.py

File .ino sudah berisi hasil sinkronisasi, jadi Arduino IDE cukup
membuka dan meng-upload sketch tersebut langsung.
"""

from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
INO = ROOT / "SMART_HEIGHT_ESP8266.ino"

BEGIN = "// === BEGIN EMBEDDED WEB ASSETS ==="
END = "// === END EMBEDDED WEB ASSETS ==="

ASSETS = [
    ("index.html", "PAGE_HTML", "HTMLASSET"),
    ("style.css", "PAGE_CSS", "CSSASSET"),
    ("script.js", "PAGE_JS", "JSASSET"),
]


def build_block() -> str:
    lines = []
    for filename, symbol, delimiter in ASSETS:
        content = (ROOT / filename).read_text(encoding="utf-8")
        closing = f"){delimiter}\""
        if closing in content:
            raise SystemExit(
                f"Delimiter PROGMEM '{delimiter}' ditemukan di {filename}. "
                "Ganti delimiter di skrip ini."
            )
        lines.append(f"const char {symbol}[] PROGMEM = R\"{delimiter}(")
        lines.append(content.rstrip("\r\n"))
        lines.append(f"){delimiter}\";")
        lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def main() -> None:
    text = INO.read_text(encoding="utf-8")
    if BEGIN not in text or END not in text:
        raise SystemExit("Marker PROGMEM tidak ditemukan di file .ino.")

    head, rest = text.split(BEGIN, 1)
    _, tail = rest.split(END, 1)

    updated = head + BEGIN + "\n" + build_block() + END + tail
    INO.write_text(updated, encoding="utf-8", newline="\n")

    for filename, symbol, _ in ASSETS:
        size = (ROOT / filename).stat().st_size
        print(f"{filename:12s} -> {symbol:10s} ({size:,} bytes)")

    print("PROGMEM berhasil disinkronisasi ke SMART_HEIGHT_ESP8266.ino")


if __name__ == "__main__":
    main()
