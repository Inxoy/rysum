"""Rysum HEJI: the music symbols the Hex-Tastatur's note names need, cut out of Bravura Text.

Bravura Text by Steinberg Media Technologies (SIL Open Font License 1.1, Reserved Font Name "Bravura"),
https://github.com/steinbergmedia/bravura (redist/otf/BravuraText.otf). A subset is a modified version
under the OFL, so it carries another name ("Rysum HEJI"); the licence travels with it
(plugin/resources/OFL_RysumHEJI.txt).

    <python with fontTools> make_heji_font.py BravuraText.otf hexatone_tunings.json RysumHEJI.otf

Kept: every character of the note names in the private use area (SMuFL) and the sharp / flat / natural.
"""
import json
import sys

from fontTools import subset
from fontTools.ttLib import TTFont


def main(src, tunings, out):
    doc = json.load(open(tunings, encoding='utf-8'))
    cps = {0x266D, 0x266E, 0x266F}
    for p in doc['presets']:
        for n in p['names']:
            cps.update(ord(c) for c in n if 0xE000 <= ord(c) <= 0xF8FF)
    font = TTFont(src)
    cmap = font.getBestCmap()
    missing = sorted(c for c in cps if c not in cmap)
    if missing:
        print('not in the font:', [hex(c) for c in missing])
    opts = subset.Options()
    opts.layout_features = ['*']
    opts.name_IDs = ['*']
    opts.name_languages = ['*']
    opts.notdef_outline = True
    sub = subset.Subsetter(opts)
    sub.populate(unicodes=sorted(c for c in cps if c in cmap))
    sub.subset(font)
    for rec in font['name'].names:
        t = rec.toUnicode()
        t2 = t.replace('Bravura Text', 'Rysum HEJI').replace('BravuraText', 'RysumHEJI')
        if rec.nameID in (1, 3, 4, 6, 16, 17, 21) and t2 != t:
            rec.string = t2
        if rec.nameID == 5:
            rec.string = t + '; Rysum HEJI: subset of Bravura Text for the Rysum organ plugin'
    if 'CFF ' in font:
        cff = font['CFF '].cff
        cff.fontNames = ['RysumHEJI']
        top = cff.topDictIndex[0]
        for k in ('FullName', 'FamilyName'):
            if hasattr(top, k):
                setattr(top, k, getattr(top, k).replace('Bravura Text', 'Rysum HEJI'))
    font.save(out)
    print(len(cps) - len(missing), 'glyphs ->', out)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2], sys.argv[3])
