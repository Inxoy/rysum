"""Hexatone's built-in tunings -> plugin/resources/hexatone_tunings.json (bundled with Rysum).

Hexatone by Marc Sabat / PLAINSOUND, GPL-3.0: https://github.com/PLAINSOUND/hexatone
(src/hexatone_tab/preset-tunings: one JSON per tuning, preset-registry.json gives the order).

    py -3 -I convert_presets.py <hexatone checkout> <output json>

What is kept per tuning: category, name, description, the scale (degrees 1..N as Scala lines:
ratios as they are, cents as they are, Hexatone's "n\\m" equal steps turned into cents), the
fundamental (Hz of the reference degree), reference and centre degree, the layout steps and the
note names / colours of degrees 0..N-1 (Hexatone indexes both by degree from 0; a trailing extra
entry for the equave is dropped).

Note names use SMuFL HEJI accidentals (drawn with Rysum HEJI, a subset of Bravura Text). A few
glyphs of Hexatone's own font (Plainsound Sans) are not in SMuFL; they are replaced by text:
U+EE5D (harmonic partial mark) -> degree sign, U+EE5C (subharmonic) -> "u", Vicentino's dots
U+EEC6..EEC8 / U+EED1..EED2 -> middle dots, U+E2FC / U+E2FD -> arrows up / down.
"""
import json
import os
import re
import sys

REPLACE = {
    0xEE5D: '°',
    0xEE5C: 'u',
    0xEEC6: '·',
    0xEEC7: '·',
    0xEEC8: '··',
    0xEED1: '·',
    0xEED2: '··',
    0xE2FC: '↑',
    0xE2FD: '↓',
}


def scale_line(v):
    t = str(v).strip().split()[0]
    m = re.fullmatch(r'(-?\d+)\\(\d+)', t)
    if m:
        return '%.9f' % (1200.0 * int(m.group(1)) / int(m.group(2)))
    if re.fullmatch(r'-?\d+\.\d*', t) or re.fullmatch(r'\d+/\d+', t):
        return t
    if re.fullmatch(r'\d+', t):
        return t + '/1'
    raise ValueError('scale entry ' + t)


# Plainsound Sans also turns typed ASCII into HEJI signs (OpenType ligatures, Hexatone's
# shared/notation/heji-normalization.js, CHROMATIC_LIGATURES): *n natural, *s sharp, *f flat, *S / *F double
LIGATURES = [('*S', ''), ('*F', ''), ('*n', ''), ('*s', ''), ('*f', '')]


def name(n):
    n = ''.join(REPLACE.get(ord(c), c) for c in n)
    for a, b in LIGATURES:
        n = re.sub(re.escape(a) + r'(?=[A-Ga-g])', b, n)
    return n


def main(src, out):
    root = os.path.join(src, 'src', 'hexatone_tab', 'preset-tunings')
    reg = json.load(open(os.path.join(root, 'preset-registry.json'), encoding='utf-8'))
    presets = []
    seen = set()
    cats = [(c['slug'], c['name'], c.get('presets', [])) for c in reg['categories']]
    for slug, cname, order in cats:
        folder = os.path.join(root, slug)
        if not os.path.isdir(folder):
            continue
        files = [p + '.json' for p in order if os.path.exists(os.path.join(folder, p + '.json'))]
        files += sorted(f for f in os.listdir(folder) if f.endswith('.json') and f not in files)
        for f in files:
            d = json.load(open(os.path.join(folder, f), encoding='utf-8'))
            n = len(d['scale'])
            presets.append({
                'category': cname,
                'file': slug + '/' + f,
                'name': d['name'],
                'description': d.get('description', ''),
                'scale': [scale_line(v) for v in d['scale']],
                'fundamental': float(d['fundamental']),
                'ref': int(d.get('reference_degree', 0)),
                'center': int(d.get('center_degree', 0)),
                'r': int(d.get('rSteps', 2)),
                'dr': int(d.get('drSteps', 1)),
                'names': [name(x) for x in d['note_names'][:n]],
                'colours': [c.lstrip('#').lower() for c in d['note_colors'][:n]],
            })
            seen.add(slug + '/' + f)
    doc = {
        'source': 'Hexatone by Marc Sabat / PLAINSOUND, GPL-3.0, https://github.com/PLAINSOUND/hexatone',
        'presets': presets,
    }
    with open(out, 'w', encoding='utf-8', newline='\n') as fh:
        json.dump(doc, fh, ensure_ascii=False, indent=0, separators=(',', ':'))
        fh.write('\n')
    print(len(presets), 'tunings ->', out)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
