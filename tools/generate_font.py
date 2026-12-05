"""Generate the CJK bitmap font. Usage: python generate_font.py FONT.otf."""

import struct
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


MAIN = Path(__file__).resolve().parents[1] / "main"


def font_bitmap(path):
    font = ImageFont.truetype(str(path), 15)
    characters = set()
    for high in range(0xB0, 0xF8):
        for low in range(0xA1, 0xFF):
            try:
                characters.add(bytes((high, low)).decode("gb2312"))
            except UnicodeDecodeError:
                pass
    for source in MAIN.glob("*.cpp"):
        characters.update(ch for ch in source.read_text(encoding="utf-8")
                          if 0x4E00 <= ord(ch) <= 0x9FFF)
    output = bytearray()
    for character in sorted(characters):
        image = Image.new("L", (16, 16))
        draw = ImageDraw.Draw(image)
        left, top, right, bottom = font.getbbox(character)
        draw.text(((16 - (right - left)) // 2 - left,
                   (16 - (bottom - top)) // 2 - top),
                  character, fill=255, font=font)
        output.extend(struct.pack(">H", ord(character)))
        for y in range(16):
            row = sum(1 << (15 - x) for x in range(16) if image.getpixel((x, y)) >= 100)
            output.extend(struct.pack(">H", row))
    (MAIN / "chinese_font.bin").write_bytes(output)


if __name__ == "__main__":
    font_bitmap(Path(sys.argv[1]))
