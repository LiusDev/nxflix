"""Makes romfs/mpv/subfont.ttf: Noto Sans plus symbols it lacks, such as the
music notes common in subtitles. The console has no other font to fall back on.

    python3 tools/make_subtitle_font.py NotoSans-Medium.ttf romfs/ui/fallback.ttf romfs/mpv/subfont.ttf

The second font (DejaVu Sans) supplies the symbols. Needs fontTools.
"""
import sys

from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont

base, symbols = TTFont(sys.argv[1]), TTFont(sys.argv[2])
have, extra = base.getBestCmap(), symbols.getBestCmap()
scale = base["head"].unitsPerEm / symbols["head"].unitsPerEm
source = symbols.getGlyphSet()
order = base.getGlyphOrder()
for ranges in ((0x2190, 0x21FF), (0x25A0, 0x26FF), (0x2700, 0x27BF)):
    for code in range(ranges[0], ranges[1] + 1):
        if code in have or code not in extra:
            continue
        name = f"symbol{code:04X}"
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
base.save(sys.argv[3])
