#!/usr/bin/env python3

from pathlib import Path
import math
import re
import xml.etree.ElementTree as ET

from fontTools.fontBuilder import FontBuilder
from fontTools.misc.transform import Transform
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.svgLib.path import parse_path

ROOT = Path(__file__).resolve().parents[1]
ICONS = {
    "CLOSE": (0xEB15, "close"),
    "UP": (0xE95A, "chevron--up"),
    "DOWN": (0xE955, "chevron--down"),
    "MONITOR": (0xEA46, "screen"),
    "SHUTDOWN": (0xEA7C, "power"),
    "SEARCH": (0xEA98, "search"),
    "TERMINAL": (0xEAD8, "terminal"),
    "SLEEP": (0xEACC, "asleep"),
    "FOLDER": (0xE9D9, "folder"),
    "FOLDER_OPEN": (0xE9D7, "folder--open"),
    "FILE_TEXT": (0xE9C7, "document"),
    "ARROW_LEFT": (0xE91C, "arrow--left"),
    "ARROW_RIGHT": (0xE91E, "arrow--right"),
    "HOME": (0xEA02, "home"),
    "HARD_DRIVE": (0xE9F8, "block-storage"),
    "USERS": (0xEAFE, "group"),
    "CLOCK": (0xE970, "time"),
    "BINARY": (0xE9BF, "code"),
    "REFRESH": (0xEA8D, "renew"),
    "IMAGE": (0xEA06, "image"),
    "CURSOR": (0xEBFF, "cursor--1"),
    "RESTART": (0xEBFE, "restart"),
}


def path_transform(value):
    if not value:
        return Transform()
    match = re.fullmatch(r"(translate|rotate)\(([^)]+)\)", value)
    if not match:
        raise ValueError(f"Unsupported Carbon SVG transform: {value}")
    values = [float(part) for part in re.split(r"[\s,]+", match[2].strip())]
    if match[1] == "translate" and len(values) == 2:
        return Transform().translate(*values)
    if match[1] == "rotate" and len(values) == 3:
        angle, x, y = values
        return Transform().translate(x, y).rotate(math.radians(angle)).translate(-x, -y)
    raise ValueError(f"Unsupported Carbon SVG transform: {value}")


def main():
    glyphs = {".notdef": TTGlyphPen(None).glyph()}
    cmap = {}
    for name, (codepoint, source) in ICONS.items():
        pen = TTGlyphPen(None)
        root = ET.parse(ROOT / "assets/icons/carbon" / f"{source}.svg").getroot()
        scale = Transform(32, 0, 0, -32, 0, 1024)
        for element in root:
            if element.tag.rsplit("}", 1)[-1] != "path":
                raise ValueError(f"Unsupported Carbon SVG element: {element.tag}")
            transform = scale.transform(path_transform(element.get("transform")))
            parse_path(element.attrib["d"], TransformPen(Cu2QuPen(pen, max_err=1.0), transform))
        glyphs[name] = pen.glyph()
        cmap[codepoint] = name

    font = FontBuilder(1024, isTTF=True)
    font.setupGlyphOrder(list(glyphs))
    font.setupCharacterMap(cmap)
    font.setupGlyf(glyphs)
    font.setupHorizontalMetrics({name: (1024, 0) for name in glyphs})
    font.setupHorizontalHeader(ascent=1024, descent=0)
    font.setupNameTable({
        "familyName": "Sodium Carbon Icons",
        "styleName": "Regular",
        "uniqueFontIdentifier": "Sodium Carbon Icons 11.94.0",
        "fullName": "Sodium Carbon Icons Regular",
        "psName": "SodiumCarbonIcons-Regular",
        "version": "Version 11.94.0",
        "copyright": "Copyright IBM Corp. Carbon icons, Apache License 2.0",
        "licenseDescription": "Apache License, Version 2.0",
        "licenseInfoURL": "https://www.apache.org/licenses/LICENSE-2.0",
    })
    font.setupOS2(sTypoAscender=1024, sTypoDescender=0, usWinAscent=1024, usWinDescent=0)
    font.setupPost()
    font.setupMaxp()
    font.font.recalcTimestamp = False
    font.font["head"].created = font.font["head"].modified = 0x7C259DC0
    font.save(ROOT / "assets/fonts/CarbonIcons.ttf")

    lines = ["#ifndef ICONS_DEF_H",
             "#define ICONS_DEF_H", ""]
    lines += [f"#define ICON_{name} 0x{codepoint:04X}" for name, (codepoint, _) in ICONS.items()]
    lines += ["", "#endif", ""]
    (ROOT / "src/user/libui/icons_def.h").write_text("\n".join(lines))


if __name__ == "__main__":
    main()
