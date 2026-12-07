#!/usr/bin/env python3
"""Generate multi-resolution Windows icon resources/pmNFO.ico (16, 32, 48, 256 px RGBA)."""

import math
import struct
import zlib
from pathlib import Path

# 5x7 crisp pixel glyphs for "pmNFO"
GLYPHS = {
    "p": [
        "00000",
        "00000",
        "11110",
        "10001",
        "10001",
        "11110",
        "10000",
        "10000",
    ],
    "m": [
        "00000",
        "00000",
        "11011",
        "10101",
        "10101",
        "10101",
        "10001",
        "00000",
    ],
    "N": [
        "10001",
        "11001",
        "10101",
        "10011",
        "10001",
        "10001",
        "10001",
        "00000",
    ],
    "F": [
        "11111",
        "10000",
        "10000",
        "11110",
        "10000",
        "10000",
        "10000",
        "00000",
    ],
    "O": [
        "01110",
        "10001",
        "10001",
        "10001",
        "10001",
        "10001",
        "01110",
        "00000",
    ],
}


def encode_png_rgba(width: int, height: int, rgba: bytearray) -> bytes:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(rgba[y * stride : (y + 1) * stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )


def render_icon(size: int) -> bytes:
    rgba = bytearray(size * size * 4)
    half = size * 0.5
    radius = size * 0.21
    inner = half - size * 0.045 - radius
    border_w = max(1.2, size * 0.036)

    # Pre-build text mask in normalized coordinates [-0.5..0.5]
    word = "pmNFO"
    char_w, char_h, gap = 5, 8, 1
    total_gw = len(word) * char_w + (len(word) - 1) * gap

    for y in range(size):
        for x in range(size):
            px = x + 0.5 - half
            py = y + 0.5 - half

            # Signed distance to rounded square
            qx = abs(px) - inner
            qy = abs(py) - inner
            dist = math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - radius
            cov = max(0.0, min(1.0, 0.6 - dist))
            if cov <= 0.0:
                continue

            # Subtle vertical Zorin gradient (#262832 -> #181920)
            gy = y / max(1, size - 1)
            r = 38.0 * (1.0 - gy) + 22.0 * gy
            g = 40.0 * (1.0 - gy) + 23.0 * gy
            b = 50.0 * (1.0 - gy) + 30.0 * gy

            # Subtle radial glow behind text
            rad = math.hypot(px, py) / half
            # A slightly stronger glow from 24 px; the 16 px image keeps its original look.
            glow = max(0.0, 1.0 - rad * 1.15) * (0.22 if size >= 24 else 0.16)
            r += 21.0 * glow
            g += 166.0 * glow
            b += 240.0 * glow

            # Outer Zorin accent border
            if dist >= -border_w:
                t = max(0.0, min(1.0, (dist + border_w) / max(0.5, border_w * 0.45)))
                r = r * (1.0 - t) + 21.0 * t
                g = g * (1.0 - t) + 166.0 * t
                b = b * (1.0 - t) + 240.0 * t

            # Centered "pmNFO" logo
            text_w = size * 0.72
            text_h = text_w * (char_h / total_gw) * 1.25
            tx = (x + 0.5 - (half - text_w * 0.5)) / text_w * total_gw
            ty = (y + 0.5 - (half - text_h * 0.5)) / text_h * char_h
            if 0.0 <= tx < total_gw and 0.0 <= ty < char_h:
                gx = int(tx)
                gy_i = int(ty)
                char_idx = gx // (char_w + gap)
                local_x = gx % (char_w + gap)
                if char_idx < len(word) and local_x < char_w:
                    ch = word[char_idx]
                    if GLYPHS[ch][gy_i][local_x] == "1":
                        if char_idx < 2:  # "pm" in calm Zorin ice-blue
                            r, g, b = 38.0, 178.0, 245.0
                        else:  # "NFO" in calm slate-silver (non-glaring)
                            r, g, b = 186.0, 206.0, 224.0

            idx = (y * size + x) * 4
            rgba[idx + 0] = int(max(0, min(255, round(r))))
            rgba[idx + 1] = int(max(0, min(255, round(g))))
            rgba[idx + 2] = int(max(0, min(255, round(b))))
            rgba[idx + 3] = int(max(0, min(255, round(cov * 255.0))))

    return encode_png_rgba(size, size, rgba)


def build_ico(out_path: Path) -> None:
    sizes = [16, 32, 48, 256]
    images = [(sz, render_icon(sz)) for sz in sizes]

    header = struct.pack("<HHH", 0, 1, len(images))
    entries = bytearray()
    payload = bytearray()
    offset = 6 + 16 * len(images)

    for sz, png_bytes in images:
        w_byte = 0 if sz >= 256 else sz
        h_byte = 0 if sz >= 256 else sz
        entries.extend(
            struct.pack("<BBBBHHII", w_byte, h_byte, 0, 0, 1, 32, len(png_bytes), offset)
        )
        payload.extend(png_bytes)
        offset += len(png_bytes)

    out_path.write_bytes(header + entries + payload)


if __name__ == "__main__":
    out = Path("resources/pmNFO.ico")
    build_ico(out)
    print(f"Generated {out} ({out.stat().st_size} bytes)")
