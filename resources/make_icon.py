"""Generate the VideoCompare Studio application icon.

The icon is a 1024 px master: two video panels (blue = reference, orange =
candidate) separated by a vertical compare/split slider. It is downscaled to a
256 px PNG for the Qt window icon and to a multi-resolution ICO for the Windows
executable.

Run from the repository root:
    python resources/make_icon.py
"""

from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent
SIZE = 1024


def rounded_rect(draw, box, radius, fill, outline=None, width=0):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def build_master():
    image = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)

    # App tile background.
    rounded_rect(draw, (32, 32, SIZE - 32, SIZE - 32), 190, "#1b2430", "#46566c", 10)

    # Reference panel (left) and candidate panel (right).
    rounded_rect(draw, (96, 226, 496, 798), 40, "#2f6fbe", "#7db3ea", 8)
    rounded_rect(draw, (528, 226, 928, 798), 40, "#c97a34", "#f0b46a", 8)

    # Simple play marks to read as video.
    draw.polygon([(258, 430), (258, 594), (392, 512)], fill=(255, 255, 255, 210))
    draw.polygon([(690, 430), (690, 594), (824, 512)], fill=(255, 255, 255, 210))

    # Compare slider: vertical line plus a round handle at the centre.
    draw.rectangle((SIZE // 2 - 9, 180, SIZE // 2 + 9, 844), fill=(245, 248, 252, 255))
    draw.ellipse((SIZE // 2 - 58, SIZE // 2 - 58, SIZE // 2 + 58, SIZE // 2 + 58),
                 fill=(245, 248, 252, 255), outline="#1b2430", width=8)
    draw.ellipse((SIZE // 2 - 22, SIZE // 2 - 22, SIZE // 2 + 22, SIZE // 2 + 22),
                 fill="#1b2430")

    return image


def main():
    master = build_master()

    png = master.resize((256, 256), Image.LANCZOS)
    png.save(ROOT / "app_icon.png")

    ico = master.resize((256, 256), Image.LANCZOS)
    ico.save(ROOT / "app_icon.ico", sizes=[(16, 16), (24, 24), (32, 32),
                                           (48, 48), (64, 64), (128, 128), (256, 256)])
    print("wrote", ROOT / "app_icon.png")
    print("wrote", ROOT / "app_icon.ico")


if __name__ == "__main__":
    main()
