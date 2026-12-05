"""Generate the built-in 2x instance icons using Pillow and macOS fonts."""
from itertools import groupby
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
SCALE = 8
FONT = "/System/Library/Fonts/Helvetica.ttc"
BG = "#181f29"

class Icon:
    def __init__(self):
        self.image = Image.new("RGBA", (26 * SCALE, 26 * SCALE))
        self.draw = ImageDraw.Draw(self.image)

    def rect(self, box, fill, edge=None):
        x, y, right, bottom = [round(p * SCALE) for p in box]
        self.draw.rectangle((x, y, right - 1, bottom - 1), fill=fill, outline=edge, width=SCALE)

    def path(self, points, color, width=1):
        self.draw.line([(round(x * SCALE), round(y * SCALE)) for x, y in points],
                       fill=color, width=round(width * SCALE))

    def mark(self, label, size, color, center=(13, 13), mono=False):
        family = "/System/Library/Fonts/Menlo.ttc" if mono else FONT
        font = ImageFont.truetype(family, round(size * SCALE), index=1)
        left, top, right, bottom = font.getbbox(label)
        self.draw.text((center[0] * SCALE - (left + right) / 2,
                        center[1] * SCALE - (top + bottom) / 2), label, font=font, fill=color)

    def output(self, size):
        return self.image.resize((size, size), Image.Resampling.LANCZOS)


def processor(mark, ink, surface, edge):
    icon = Icon()
    if mark == "H":
        for y in (7, 10.5, 14, 17.5):
            icon.rect((2.5, y, 5.5, y + 1.25), edge)
            icon.rect((20.5, y, 23.5, y + 1.25), edge)
        icon.rect((5.5, 4, 20.5, 22), surface, edge)
        icon.mark(mark, 12, ink)
    else:
        for x in (5.5, 10, 14.5, 19):
            icon.rect((x, 3, x + 1.3, 6), edge)
            icon.rect((x, 20, x + 1.3, 23), edge)
        icon.rect((2, 6, 24, 20), surface, edge)
        icon.mark(mark, 8.65 if mark == "603e" else 10, ink)
    return icon


def be_window():
    i = Icon()
    i.rect((3, 5, 23, 22), "#202b43", "#99acd2")
    i.rect((4, 6, 22, 9), "#324a72")
    i.rect((6, 7, 8, 8), "#dce9ff")
    i.rect((6, 11, 14, 19), "#f36b72")
    i.rect((15, 11, 20, 16), "#649bff")
    i.rect((15, 17, 20, 19), "#3d69bb")
    return i


def monitor():
    i = Icon()
    i.rect((2, 4, 24, 19), "#30444d", "#9fc9bb")
    i.rect((4.5, 6.5, 21.5, 16.5), "#162934")
    i.path([(7, 13), (10, 13), (10, 10), (16, 10), (16, 13), (19, 13)], "#72dfc5")
    i.rect((11, 19, 15, 21), "#9fc9bb")
    i.rect((7, 21, 19, 23), "#6a8e88")
    return i


def tower():
    i = Icon()
    i.rect((5, 3, 21, 23), "#5c4c38", "#d0ad79")
    i.rect((7.5, 5.5, 18.5, 14), "#292a28")
    i.rect((9, 7, 17, 8.3), "#c9a372")
    i.rect((9, 10, 17, 11.3), "#c9a372")
    i.rect((9, 17, 12, 19), "#8ce4a4")
    i.rect((14, 17, 17, 19), "#ff9c65")
    return i


def terminal():
    i = Icon()
    i.rect((2.5, 5, 23.5, 21), "#252240", "#a7a1e7")
    i.rect((3.5, 6, 22.5, 8.5), "#504677")
    i.path([(7, 11), (10.5, 14), (7, 17)], "#edceff", 1.45)
    i.rect((13, 16.2, 19, 17.5), "#95a7ff")
    return i


def floppy():
    i = Icon()
    i.rect((4, 3, 22, 23), "#2a435d", "#8dbcf1")
    i.rect((7, 4, 19, 11), "#8dbcf1")
    i.rect((14, 4, 17, 9), "#283c55")
    i.rect((7, 15, 19, 21), "#e5dcc2")
    i.rect((9, 17, 17, 18), "#98689c")
    i.rect((9, 19, 14, 20), "#98689c")
    return i


def disk():
    i = Icon()
    for y, surface, light in [(4.5, "#483a2d", "#ffbc77"), (11, "#354751", "#7bc6e8"), (17.5, "#353c50", "#aeaff0")]:
        i.rect((2.5, y, 23.5, y + 5), surface, light)
        i.rect((6, y + 2, 12, y + 3), light)
        i.rect((18, y + 1.8, 20, y + 3.2), "#d9e6a5")
    return i


def circuit():
    i = Icon()
    i.rect((3, 3, 23, 23), "#233d35", "#75af93")
    i.path([(6, 7), (10, 7), (10, 10)], "#a5dbae")
    i.path([(16, 10), (16, 6), (20, 6)], "#a5dbae")
    i.path([(10, 16), (10, 20), (6, 20)], "#a5dbae")
    i.path([(16, 16), (16, 20), (20, 20)], "#a5dbae")
    i.rect((9, 9, 17, 17), "#bca55b", "#f1d77b")
    i.rect((11, 11, 15, 15), "#426655")
    return i


def dual_core():
    i = Icon()
    i.rect((2, 5, 12.5, 17), "#4c3652", "#dd9bf0")
    i.rect((13.5, 9, 24, 21), "#254456", "#7ecde4")
    i.rect((5, 8, 9.5, 14), "#dd9bf0")
    i.rect((16.5, 12, 21, 18), "#7ecde4")
    i.path([(7, 17), (7, 21), (13.5, 21)], "#a48ac0", 1.6)
    i.path([(12.5, 5), (19, 5), (19, 9)], "#7c9bc8", 1.6)
    return i


def jack():
    i = Icon()
    i.rect((3, 3, 23, 23), "#34463c", "#a6cb8d")
    i.rect((6, 7, 20, 17), "#142a2d")
    i.rect((10, 17, 16, 20), "#142a2d")
    for x in (8, 11, 14, 17):
        i.rect((x, 7, x + 1.25, 11), "#efd685")
    i.rect((6, 5, 8, 6), "#a7e19c")
    i.rect((18, 5, 20, 6), "#f7b571")
    return i


def signal():
    i = Icon()
    i.rect((2.5, 5, 23.5, 21), "#403234", "#c38d7f")
    for x in (7, 13, 19):
        i.rect((x, 7, x + .4, 19), "#69504d")
    i.path([(5, 15), (9, 15), (9, 9), (14, 9), (14, 17), (18, 17), (18, 12), (21, 12)], "#ffcd91", 1.6)
    return i


def archive():
    i = Icon()
    i.rect((3, 6, 23, 10), "#d8b76d", "#f0d397")
    i.rect((5, 10, 21, 22), "#63513a", "#d8b76d")
    i.rect((9, 13, 17, 17), "#f0d397")
    i.rect((11, 14.5, 15, 15.5), "#726047")
    return i


def mosaic():
    i = Icon()
    i.rect((3, 3, 12, 12), "#6ec2ff")
    i.rect((14, 3, 23, 12), "#b7a1f2")
    i.rect((3, 14, 12, 23), "#f99776")
    i.rect((14, 14, 23, 23), "#f1d57d")
    for x, y, color in [(3, 3, "#3e83c7"), (14, 3, "#7f6ab9"), (3, 14, "#c56750"), (14, 14, "#b38e47")]:
        i.rect((x, y + 6, x + 9, y + 9), color)
        i.rect((x + 6, y, x + 9, y + 6), color)
    return i


defaults = [
    ("ppc-603", "PPC 603", processor("603", "#c2dbff", "#263f63", "#7aa3d5")),
    ("ppc-603e", "PPC 603e", processor("603e", "#c0f3e3", "#28463f", "#78ad9b")),
    ("hobbit", "Hobbit", processor("H", "#ffe1ac", "#483b29", "#bd9a63")),
]
presets = [
    ("be-red-blue", "Be Red / Blue", be_window()),
    ("crt", "CRT", monitor()),
    ("tower", "Tower", tower()),
    ("terminal", "Terminal", terminal()),
    ("floppy", "Floppy Disk", floppy()),
    ("drive-stack", "Drive Stack", disk()),
    ("circuit-board", "Circuit Board", circuit()),
    ("dual-core", "Dual Processor", dual_core()),
    ("network", "Network Jack", jack()),
    ("signal", "Signal", signal()),
    ("archive", "Archive Box", archive()),
    ("mosaic", "Color Tiles", mosaic()),
]

def main():
    lines = [
        "/* Generated by tools/assets/generate_instance_icons.py. */",
        "static const uint32_t *const instance_icon_pixels[BEBOX_ICON_COUNT] = {",
    ]
    for key, _, icon in defaults + presets:
        image = Image.new("RGBA", (52, 52), BG)
        image.alpha_composite(icon.output(52))
        lines.append(f"    [BEBOX_ICON_{key.upper().replace('-', '_')}] = (const uint32_t[]){{")
        runs = []
        for color, group in groupby(image.convert("RGB").getdata()):
            remaining = sum(1 for _ in group)
            while remaining:
                count = min(remaining, 255)
                runs.append(f"0x{count:02x}{bytes(color).hex()}u")
                remaining -= count
        for start in range(0, len(runs), 8):
            lines.append("        " + ", ".join(runs[start:start + 8]) + ",")
        lines.append("    },")
    lines.append("};")
    (ROOT / "src/platform/host_instance_icons_data.inc").write_text(
        "\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
