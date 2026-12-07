#!/usr/bin/env python3
"""Generate include/embedded_fonts.h from the vendored bitmap font binaries."""

import hashlib
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
FONT_DIR = REPO_ROOT / "assets" / "fonts"
OUTPUT = REPO_ROOT / "include" / "embedded_fonts.h"

FONT_FILES = {
    "vga": (FONT_DIR / "VGA8.F16", "24edd76cac479e9735b82551185be0429e3f22bb"),
    "topaz": (FONT_DIR / "Topaz_a1200_v1.0.raw", "068f6488d2224df9bf1be25a95d215b62b0908fe"),
}

EXPECTED_SIZE = 4096

# Traditional CP437 display glyphs for the control-code range.
# Index 0x00 has no distinct glyph; the space glyph is at index 0x20.
CP437_CONTROL_GLYPHS = [
    0x0000, 0x263A, 0x263B, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022,
    0x25D8, 0x0009, 0x000A, 0x2642, 0x2640, 0x000D, 0x266A, 0x266B,
    0x263C, 0x25BA, 0x25C4, 0x2195, 0x203C, 0x00B6, 0x00A7, 0x25AC,
    0x21A8, 0x2191, 0x2193, 0x2192, 0x2190, 0x221F, 0x2194, 0x25B2,
]


def git_blob_sha(path: Path) -> str:
    data = path.read_bytes()
    header = f"blob {len(data)}\0".encode()
    return hashlib.sha1(header + data).hexdigest()


def verify_font(name: str) -> bytes:
    path, expected_sha = FONT_FILES[name]
    if not path.is_file():
        raise RuntimeError(f"Missing font file: {path}")
    data = path.read_bytes()
    if len(data) != EXPECTED_SIZE:
        raise RuntimeError(f"{path}: expected {EXPECTED_SIZE} bytes, got {len(data)}")
    actual_sha = git_blob_sha(path)
    if actual_sha != expected_sha:
        raise RuntimeError(f"{path}: SHA mismatch: {actual_sha} != {expected_sha}")
    return data


def vga_codepoint(index: int) -> int:
    if index < 0x20:
        return CP437_CONTROL_GLYPHS[index]
    if index == 0x7F:
        return 0x2302
    return ord(bytes([index]).decode("cp437"))


def topaz_codepoint(index: int) -> int:
    # Topaz follows ISO-8859-1 for the printable range.
    if 0x20 <= index <= 0xFF:
        return index
    return 0


def format_array(data: bytes, name: str, indent: str = "    ") -> str:
    lines = [f"{indent}// {name}: {len(data)} bytes"]
    row = []
    for i, byte in enumerate(data):
        row.append(f"0x{byte:02X}")
        if (i + 1) % 16 == 0:
            lines.append(indent + ", ".join(row) + ",")
            row = []
    return "\n".join(lines)


def format_codepoints(codepoints: list[int], name: str, indent: str = "    ") -> str:
    lines = [f"{indent}// {name}: Unicode codepoint for each glyph index"]
    row = []
    for i, cp in enumerate(codepoints):
        row.append(f"U'\\u{cp:04X}'")
        if (i + 1) % 8 == 0:
            lines.append(indent + ", ".join(row) + ",")
            row = []
    return "\n".join(lines)


def generate() -> str:
    vga_data = verify_font("vga")
    topaz_data = verify_font("topaz")

    vga_cps = [vga_codepoint(i) for i in range(256)]
    topaz_cps = [topaz_codepoint(i) for i in range(256)]

    header = """#pragma once

#include <array>
#include <cstdint>

namespace pmnfo {
namespace embedded_fonts {

constexpr std::size_t glyph_width = 8;
constexpr std::size_t glyph_height = 16;
constexpr std::size_t glyph_count = 256;
constexpr std::size_t bytes_per_font = 4096;

inline constexpr std::array<std::uint8_t, bytes_per_font> vga = {{
"""

    middle = """}};

inline constexpr std::array<std::uint8_t, bytes_per_font> topaz = {{
"""

    after_topaz = """}};

inline constexpr std::array<char32_t, glyph_count> vga_codepoints = {{
"""

    after_vga_cps = """}};

inline constexpr std::array<char32_t, glyph_count> topaz_codepoints = {{
"""

    footer = """}};

} // namespace embedded_fonts
} // namespace pmnfo
"""

    parts = [
        header,
        format_array(vga_data, "IBM VGA 8x16"),
        middle,
        format_array(topaz_data, "Amiga Topaz 8x16"),
        after_topaz,
        format_codepoints(vga_cps, "VGA CP437 codepoints"),
        after_vga_cps,
        format_codepoints(topaz_cps, "Topaz ISO-8859-1 codepoints"),
        footer,
    ]
    return "".join(parts)


def main() -> int:
    try:
        OUTPUT.write_text(generate(), encoding="utf-8")
        print(f"Generated {OUTPUT}")
        return 0
    except RuntimeError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
