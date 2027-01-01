#!/usr/bin/env python3
"""
CS:GO Project, 13 Dec 2026: makes csgo/panorama/fonts/csgoproject-sans.ttf,
the launcher's text font (Sofia Sans, bold) for the game's own screens, as the
font family "CSSans". The game loads every font file in that folder whose name
has "csgoproject" in it (fonts.conf), the same way it loads CSBrand and CSText.

    python3 tools/make_cs_sans_font.py <launcher/assets/fonts/SofiaSans-Variable.ttf> <out.ttf>

Needs fonttools (pip install fonttools). Sofia Sans is under the SIL Open Font
License; its licence text goes next to the font as OFL-SofiaSans.txt.
"""
import sys
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

def main():
    src, out = sys.argv[1], sys.argv[2]
    font = instancer.instantiateVariableFont(TTFont(src), {"wght": 700})
    for record in list(font["name"].names):
        if record.nameID in (1, 4, 6, 16):
            record.string = "CSSans"
        elif record.nameID in (2, 17):
            record.string = "Regular"
        elif record.nameID in (3,):
            record.string = "CSSans-Regular-CsgoProject"
    # one face used at "normal" weight, like CSText
    font["OS/2"].usWeightClass = 400
    font["OS/2"].fsSelection = (font["OS/2"].fsSelection & ~0x21) | 0x40
    font["head"].macStyle = 0
    font.save(out)
    print("made", out, len(font.getGlyphOrder()), "glyphs")

if __name__ == "__main__":
    main()
