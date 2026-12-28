#!/usr/bin/env python3
"""源泉丸ゴシック (GenSenRounded2 JP) から M5Paper 用のフォントを作る。

使い方: python tools/make_font.py GenSenRounded2JP-R.otf data/GenSenRoundedJP-R.ttf
必要なもの: pip install fonttools

M5EPD の描画ライブラリは CFF 形式を読めず、フォントを置くメモリも約 4.25 MB しかない。
そのため、日本語の表示に使う文字だけを残し、輪郭を TrueType 形式に変換する。
"""
import sys

from fontTools import subset
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont

MAX_SIZE = 136 * 32 * 1024  # font_memory.cpp が使う上位 PSRAM の容量
MAX_ERROR = 2.0             # 輪郭の変換誤差 (1/1000 em)。100px の文字でも 0.2px 以下


def encoded(char, encoding):
    try:
        return char.encode(encoding)
    except UnicodeEncodeError:
        return b""


def characters():
    chars = set()
    for first, last in ((0x20, 0x7E), (0xA0, 0x17F), (0x2010, 0x203F), (0x2070, 0x214F),
                        (0x2190, 0x21FF), (0x2460, 0x24FF), (0x25A0, 0x26FF), (0x3000, 0x30FF)):
        chars.update(range(first, last + 1))
    for code in range(0x80, 0x10000):
        char = chr(code)
        big5 = encoded(char, "big5")
        if (encoded(char, "cp932")                        # Windows の日本語 (JIS 第1・第2水準など)
                or len(encoded(char, "euc_jis_2004")) == 2    # JIS 第3水準 (「頰」「剝」など)
                or b"\xa4\x40" <= big5 <= b"\xc6\x7e"):       # 中国語の曲名によく使う漢字
            chars.add(code)
    return chars


def kana_spacing(font):
    """かな・かぎ括弧・中黒を詰めて組むための、グリフごとの (移動量, 幅の増減)。"""
    cmap = font.getBestCmap()
    targets = {cmap.get(code) for code in [*range(0x3008, 0x3012), *range(0x3041, 0x3100)]}
    gpos = font["GPOS"].table
    spacing = {}
    for record in gpos.FeatureList.FeatureRecord:
        if record.FeatureTag != "palt":
            continue
        for index in record.Feature.LookupListIndex:
            for table in gpos.LookupList.Lookup[index].SubTable:
                table = getattr(table, "ExtSubTable", table)
                for i, name in enumerate(table.Coverage.glyphs):
                    value = table.Value if table.Format == 1 else table.Value[i]
                    if name in targets:
                        spacing[name] = (getattr(value, "XPlacement", 0), getattr(value, "XAdvance", 0))
    return spacing


def main(source, output):
    options = subset.Options(layout_features=[], notdef_outline=True, hinting=False, desubroutinize=True)
    options.drop_tables += ["GSUB", "GPOS", "GDEF", "BASE", "VORG", "vhea", "vmtx"]
    font = TTFont(source)
    spacing = kana_spacing(font)
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=characters())
    subsetter.subset(font)

    glyph_set = font.getGlyphSet()
    glyphs, metrics = {}, {}
    for name in font.getGlyphOrder():
        pen = TTGlyphPen(None)
        shift = (1, 0, 0, 1, spacing.get(name, (0, 0))[0], 0)
        glyph_set[name].draw(TransformPen(Cu2QuPen(pen, MAX_ERROR, reverse_direction=True), shift))
        glyphs[name] = pen.glyph()
    builder = FontBuilder(font["head"].unitsPerEm, isTTF=True)
    builder.setupGlyphOrder(font.getGlyphOrder())
    builder.setupCharacterMap(font.getBestCmap())
    builder.setupGlyf(glyphs)
    for name, (advance, _) in font["hmtx"].metrics.items():
        advance += spacing.get(name, (0, 0))[1]
        metrics[name] = (advance, getattr(builder.font["glyf"][name], "xMin", 0))
    builder.setupHorizontalMetrics(metrics)
    builder.setupHorizontalHeader(ascent=font["hhea"].ascent, descent=font["hhea"].descent)
    builder.setupPost(keepGlyphNames=False)
    for table in ("OS/2", "name"):  # 著作権とライセンスの表示を引き継ぐ
        builder.font[table] = font[table]
    builder.save(output)

    size = open(output, "rb").seek(0, 2)
    print(f"{output}: {len(glyphs)} glyphs, {size} bytes (limit {MAX_SIZE})")
    if size > MAX_SIZE:
        sys.exit("メモリに収まりません")


if __name__ == "__main__":
    main(*sys.argv[1:])
