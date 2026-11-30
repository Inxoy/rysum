"""Sweet-spot map: how well the direction cues of "Gelernter Raum" and of Binaural -> Transaural survive
when the listener is not in the middle between the two loudspeakers.

    pip install numpy matplotlib
    RYSUM_ONLY_LEARNED=1 RysumRenderTest <samples> <out>      (writes <out>/learned_space_design.csv)
    python scripts/sweetspot_map.py <out>/learned_space_design.csv <figure folder> [--angle 30] [--dist 2]
                                    [--decorrelate-above 2000] [--fabian plugin/resources/fabian_hrir.bin]

A free-field model: two loudspeakers at +-angle, dist metres in front of the middle; a listener anywhere on a
grid around the middle, always looking to the front. What reaches each ear is the sum of both speakers, each
through the FABIAN HRTF of its direction as seen from that listener, delayed and attenuated by its own
distance - off the middle the same signal arrives twice at different times (comb filtering).

The speaker feeds for a test direction:
  - Gelernter Raum: the designed magnitudes (the C++ design itself, exported by the render test - not
    re-implemented here), one per speaker; level and spectrum only, the same phase in both;
  - Binaural -> Transaural: FABIAN's HRTF of the direction as the target for the ears, the crosstalk
    cancelled for the middle (a regularised inverse of the 2x2 speaker-to-ear matrix there).

From the ear spectra (1/6 octave bands) three cues are read: the notch frequency (4.5 .. 14 kHz, against a
smoothed spectrum), the Blauert band ratio (3.8 kHz against 1 kHz) and the level difference between the ears
(0.5 .. 6 kHz). The map shows, per listening position, how far each cue is from what the same method gives
in the middle, averaged over the test directions - a robust method keeps its cues wherever one sits.

--decorrelate-above f: the coded part of the two feeds treated as uncorrelated above f Hz (powers add instead
of amplitudes) - the mitigation "partial decorrelation" of the outline, in its limit.
"""
import argparse
import csv
import os
import struct
import zlib

import numpy as np

C = 343.0
FS = 48000.0
NFFT = 512


def load_fabian(path):
    raw = zlib.decompress(open(path, 'rb').read())
    tag, version, dirs, length, rate, scale = struct.unpack_from('<4sIIIdf', raw, 0)
    assert tag == b'RHRF'
    off = struct.calcsize('<4sIIIdf')
    pos = np.frombuffer(raw, '<f4', dirs * 2, off).reshape(dirs, 2)
    off += dirs * 2 * 4
    ir = np.frombuffer(raw, '<i2', dirs * 2 * length, off).reshape(dirs, 2, length).astype(np.float64) * scale
    spec = np.fft.rfft(ir, NFFT, axis=2)  # [dir][ear][bin]
    az, el = np.radians(pos[:, 0]), np.radians(pos[:, 1])
    vec = np.stack([np.cos(el) * np.cos(az), np.cos(el) * np.sin(az), np.sin(el)], 1)
    return vec, spec, rate


def nearest(vec, az_deg, el_deg):
    a, e = np.radians(az_deg), np.radians(el_deg)
    v = np.array([np.cos(e) * np.cos(a), np.cos(e) * np.sin(a), np.sin(e)])
    return int(np.argmax(vec @ v))


def load_design(path):
    d = {}
    with open(path) as f:
        for row in csv.DictReader(f):
            key = (int(row['az']), int(row['el']), int(row['speaker']))
            d.setdefault(key, []).append((float(row['hz']), float(row['design_db'])))
    out = {}
    for k, v in d.items():
        v.sort()
        out[k] = (np.log2([x[0] for x in v]), np.array([x[1] for x in v]))
    return out


def bands():
    centres = 200.0 * 2.0 ** (np.arange(0, 6.4 * 6 + 1) / 6.0)
    centres = centres[centres <= 16000.0]
    f = np.fft.rfftfreq(NFFT, 1.0 / FS)
    idx = [np.where((f >= c / 2 ** (1 / 12)) & (f < c * 2 ** (1 / 12)))[0] for c in centres]
    # (narrow low bands: at least the nearest bin)
    idx = [i if len(i) else np.array([int(round(c / FS * NFFT))]) for i, c in zip(idx, centres)]
    return centres, idx


def band_db(power, idx):
    return np.array([10 * np.log10(np.mean(power[..., i], axis=-1) + 1e-20) for i in idx]).T


def cues(db_l, db_r, centres):
    """notch (log2 Hz), band ratio (dB), level difference (dB) from two ears' band levels"""
    mean = 0.5 * (db_l + db_r)
    # the notch: deepest dip against the spectrum smoothed over +-1 octave
    smooth = np.array([np.mean(mean[max(0, i - 6):i + 7]) for i in range(len(centres))])
    sel = (centres >= 4500) & (centres <= 14000)
    dip = (mean - smooth)[sel]
    notch = np.log2(centres[sel][int(np.argmin(dip))])
    b = lambda fc: mean[int(np.argmin(np.abs(np.log2(centres / fc))))]
    ratio = b(3800) - b(1000)
    sel2 = (centres >= 500) & (centres <= 6000)
    ild = float(np.mean((db_l - db_r)[sel2]))
    return notch, ratio, ild


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('design')
    ap.add_argument('out')
    ap.add_argument('--angle', type=float, default=30.0)
    ap.add_argument('--dist', type=float, default=2.0)
    ap.add_argument('--decorrelate-above', type=float, default=0.0)
    ap.add_argument('--fabian', default=os.path.join(os.path.dirname(__file__), '..', 'plugin', 'resources',
                                                     'fabian_hrir.bin'))
    ap.add_argument('--step', type=float, default=0.1)
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)

    vec, hrtf, rate = load_fabian(args.fabian)
    assert abs(rate - FS) < 1
    design = load_design(args.design)
    centres, idx = bands()
    f = np.fft.rfftfreq(NFFT, 1.0 / FS)
    w = 2 * np.pi * f

    a = np.radians(args.angle)
    spk = np.array([[args.dist * np.cos(a), args.dist * np.sin(a)],      # left (AmbiX: +y = left)
                    [args.dist * np.cos(a), -args.dist * np.sin(a)]])
    tests = [(az, el) for el in (-30, 0, 30, 60) for az in (0, 45, 90, 135, 180, -135, -90, -45)
             if (az, el, 0) in design]

    def design_gain(az, el, s):
        x, y = design[(az, el, s)]
        return 10 ** (np.interp(np.log2(np.maximum(f, 20.0)), x, y) / 20)

    def plant(p):
        """[ear][speaker][bin]: from each speaker to each ear at listening position p (looking to +x)"""
        m = np.zeros((2, 2, len(f)), complex)
        for s in range(2):
            d = spk[s] - p
            r = float(np.hypot(*d))
            k = nearest(vec, np.degrees(np.arctan2(d[1], d[0])), 0.0)
            for e in range(2):
                m[e, s] = hrtf[k, e] * np.exp(-1j * w * r / C) * (args.dist / r)
        return m

    centre = np.array([0.0, 0.0])
    m0 = plant(centre)
    # crosstalk cancellation for the middle: C = (M^H M + beta)^-1 M^H, per bin
    ctc = np.zeros((2, 2, len(f)), complex)
    for b in range(len(f)):
        M = m0[:, :, b]
        beta = 0.03 * np.real(np.trace(M.conj().T @ M)) / 2
        ctc[:, :, b] = np.linalg.solve(M.conj().T @ M + beta * np.eye(2), M.conj().T)
    feeds_learned = {t: np.stack([design_gain(t[0], t[1], 0), design_gain(t[0], t[1], 1)]) for t in tests}
    feeds_tr = {}
    for t in tests:
        target = hrtf[nearest(vec, t[0], t[1])]  # [ear][bin]
        feeds_tr[t] = np.einsum('seb,eb->sb', ctc, target)

    def ear_power(m, feeds, decor):
        amp = np.einsum('esb,sb->eb', m, feeds)
        p = np.abs(amp) ** 2
        if decor > 0:
            hi = f > decor
            p[:, hi] = np.sum(np.abs(m[:, :, hi] * feeds[None, :, hi]) ** 2, axis=1)
        return p

    def features(p_pos, method):
        m = plant(p_pos)
        out = []
        for t in tests:
            feeds = feeds_learned[t] if method == 0 else feeds_tr[t]
            p = ear_power(m, feeds, args.decorrelate_above if method == 0 else 0.0)
            db = band_db(p, idx)
            out.append(cues(db[0], db[1], centres))
        return np.array(out)

    ref = [features(centre, 0), features(centre, 1)]
    xs = np.arange(-1.5, spk[0, 0] - 0.4 + 1e-9, args.step)  # towards the speakers (not into them)
    ys = np.arange(-1.5, 1.5 + 1e-9, args.step)
    err = np.zeros((2, 3, len(xs), len(ys)))
    for i, x in enumerate(xs):
        for j, y in enumerate(ys):
            for method in range(2):
                d = np.abs(features(np.array([x, y]), method) - ref[method])
                err[method, :, i, j] = d.mean(axis=0)

    names = ['Gelernter Raum', 'Binaural -> Transaural']
    cue_names = ['notch (octaves)', 'band ratio 3.8k/1k (dB)', 'ear level difference (dB)']
    limits = [1 / 3, 3.0, 3.0]
    lines = [f'speakers +-{args.angle:g} deg at {args.dist:g} m, decorrelated above '
             f'{args.decorrelate_above:g} Hz (0 = not), {len(tests)} test directions']
    rr = np.hypot(*np.meshgrid(xs, ys, indexing='ij'))
    for method in range(2):
        for c in range(3):
            e = err[method, c]
            lines.append(f'{names[method]:24s} {cue_names[c]:28s} mean within 0.5 m {e[rr <= 0.5].mean():6.2f}, '
                         f'within 1 m {e[rr <= 1.0].mean():6.2f}; area within {limits[c]:.2f}: '
                         f'{100 * np.mean(e <= limits[c]):5.1f} %')
    txt = '\n'.join(lines)
    print(txt)
    open(os.path.join(args.out, 'sweetspot_summary.txt'), 'w').write(txt + '\n')

    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    fig, axes = plt.subplots(2, 3, figsize=(13, 8.2), constrained_layout=True)
    for c in range(3):
        vmax = max(err[:, c].max(), limits[c] * 1.5)
        for method in range(2):
            axp = axes[method, c]
            im = axp.imshow(err[method, c].T, origin='lower', extent=[xs[0], xs[-1], ys[0], ys[-1]],
                            cmap='magma', vmin=0, vmax=vmax, aspect='equal')
            axp.contour(xs, ys, err[method, c].T, levels=[limits[c]], colors='w', linewidths=0.8)
            axp.plot(spk[:, 0], spk[:, 1], 's', color='c', ms=6)
            axp.set_xlim(xs[0], spk[0, 0] + 0.2)
            axp.plot([0], [0], '+', color='w', ms=9)
            axp.set_title(f'{names[method]}: {cue_names[c]}', fontsize=9)
            axp.set_xlabel('to the front (m)')
            axp.set_ylabel('to the left (m)')
        fig.colorbar(im, ax=axes[:, c], shrink=0.7)
    suffix = '' if args.decorrelate_above <= 0 else f'_decor{int(args.decorrelate_above)}'
    fig.suptitle('Cue error against the middle, averaged over the test directions (white line: '
                 '1/3 octave / 3 dB)', fontsize=10)
    path = os.path.join(args.out, f'sweetspot_map{suffix}.png')
    fig.savefig(path, dpi=130)
    print('wrote', path)


if __name__ == '__main__':
    main()
