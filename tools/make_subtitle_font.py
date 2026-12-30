"""Makes romfs/mpv/subfont.ttf: Nunito Sans Bold, plus what it lacks from two
other fonts: Greek and rarer letters from Noto Sans, and symbols, such as the
music notes common in subtitles, from DejaVu Sans. The console has no other font
to fall back on.

    python3 tools/make_subtitle_font.py 'NunitoSans[YTLC,opsz,wdth,wght].ttf' 'NotoSans[wdth,wght].ttf' \\
        romfs/ui/fallback.ttf romfs/mpv/subfont.ttf

The first two are in https://github.com/google/fonts, under ofl/. Needs fontTools.
"""
import sys

from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

base = instancer.instantiateVariableFont(TTFont(sys.argv[1]), {"wght": 700, "wdth": 100, "opsz": 12, "YTLC": 500})
letters = instancer.instantiateVariableFont(TTFont(sys.argv[2]), {"wght": 700, "wdth": 100})
symbols = TTFont(sys.argv[3])

for number, text in ((1, "Nunito Sans"), (2, "Bold"), (4, "Nunito Sans Bold"), (6, "NunitoSans-Bold"), (16, None), (17, None), (25, None)):
    base["name"].removeNames(nameID=number)
    if text:
        base["name"].setName(text, number, 3, 1, 0x409)
base["OS/2"].usWeightClass = 700
base["OS/2"].fsSelection = base["OS/2"].fsSelection & ~0x40 | 0x20
base["head"].macStyle = 1

have = set(base.getBestCmap())
order = base.getGlyphOrder()
for font, ranges in ((letters, ((0x20, 0xFFFF),)), (symbols, ((0x2190, 0x21FF), (0x25A0, 0x26FF), (0x2700, 0x27BF)))):
    scale = base["head"].unitsPerEm / font["head"].unitsPerEm
    source, extra = font.getGlyphSet(), font.getBestCmap()
    for code in sorted(extra):
        if code in have or not any(first <= code <= last for first, last in ranges):
            continue
        have.add(code)
        name = f"extra{code:04X}"
        recording = DecomposingRecordingPen(source)
        source[extra[code]].draw(recording)
        pen = TTGlyphPen(None)
        recording.replay(TransformPen(pen, (scale, 0, 0, scale, 0, 0)))
        order.append(name)
        base["glyf"].glyphs[name] = pen.glyph()
        base["glyf"].glyphs[name].recalcBounds(base["glyf"])
        base["hmtx"][name] = (round(source[extra[code]].width * scale), getattr(base["glyf"].glyphs[name], "xMin", 0))
        for table in base["cmap"].tables:
            if table.isUnicode() and table.format in (4, 12):
                table.cmap[code] = name
base.setGlyphOrder(order)
base["glyf"].glyphOrder = order
base.save(sys.argv[4])
