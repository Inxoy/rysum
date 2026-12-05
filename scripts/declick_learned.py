"""Take the recorded key clicks out of the pipe samples with learned adaptive filters (prototype).

The clicks in the recordings are not only millisecond spikes: the key action's noise is a crack and
a low thump that lasts a few hundred milliseconds (the recordings in noise/clicks*: median 0.4-0.6 s,
a third of the energy below 200 Hz). An interpolator over short gaps cannot take the thump out.

How:
* Training pairs without a click-free original: clean = a stretch of a pipe's held tone (no key
  moves there), given a made attack (rise 10-80 ms, a chiff-like noise burst) and sometimes a release;
  noisy = clean + a real key-click recording of this organ at its own level (+-), random EQ, placed
  where the keys go down / up. Held out: one whole stop and a fifth of the click files.
* The network looks at the STFT (1024 / 256 at 48 kHz) and predicts, for every bin of every frame,
  a complex filter over the frames around it (deep filtering): out(t, f) = sum_k H_k(t, f) X(t + k, f),
  k = -2..2. It starts as the identity (H_0 = 1), so a sound without clicks passes unchanged.
  A small conv front end + a bidirectional GRU over the frames (offline: it may look ahead).
* Applying: only inside the key-down / key-up windows (crossfaded in), never in the loop; every file
  keeps its length; the loop stays bit for bit.

* The AR prototype (declick_pipes.py) takes the crack better; the learned filter takes the thump.
  "apply" writes both and the hybrid (AR first, then the learned filter), and an A/B file: for each
  pipe the attack before / AR / learned / hybrid, then the release in the same order.

    python scripts/declick_learned.py train --lib rysum-samples --out D:/declick_ml/run1 --steps 3000
    python scripts/declick_learned.py score --lib rysum-samples --model D:/declick_ml/run1/model_last.pt
    python scripts/declick_learned.py apply --lib rysum-samples --model D:/declick_ml/run1/model_last.pt --out D:/declick_ml/apply1 [--all]

Needs numpy, scipy, soundfile and PyTorch (CPU is enough: about 70 min for 3000 steps on 6 threads).
Never writes into the sample library; the trained weights stay outside the repository.
"""
import argparse, json, math, random, sys, time
from pathlib import Path

import numpy as np
import soundfile as sf
import torch
import torch.nn as nn
import torch.nn.functional as F
from scipy.signal import butter, sosfilt

SR = 48000
NFFT, HOP = 1024, 256
NB = NFFT // 2 + 1
TAPS = (-2, -1, 0, 1, 2)
SEG = SR // 2  # 0.5 s training crops (the click is local; the rest is steady tone)
HOLD_EVERY = 6  # held out: every 6th pipe of every stop (and a fifth of the click files)
DOWN_AFTER, UP_BEFORE, LOOP_GUARD, FADE = 0.6, 0.15, 2048, 0.02


# ---------------------------------------------------------------- data
def load_lib(lib):
    meta = json.load(open(lib / 'rysum_samples.json', encoding='utf-8'))
    pipes = []
    for st in meta['stops']:
        for p in st['pipes']:
            f = lib / p['file']
            if not f.exists():
                continue
            y, sr = sf.read(f, dtype='float32')
            if y.ndim > 1:
                y = y.mean(1)
            assert sr == SR
            pipes.append(dict(stop=st['id'], p=p, y=y, held=(len([q for q in pipes if q['stop'] == st['id']]) % HOLD_EVERY) == HOLD_EVERY - 1))
    return pipes


def load_clicks(lib):
    out = []
    for d in ('clicks', 'clicks_oct30'):
        for f in sorted((lib / 'noise' / d).glob('*.wav')):
            y, sr = sf.read(f, dtype='float32')
            if y.ndim > 1:
                y = y.mean(1)
            kind = f.stem.split('_')[0]
            out.append(dict(name=f'{d}/{f.stem}', kind=kind, y=y))
    return out


def sustain(p, y):
    a = p['p']['attack_end'] + int(0.05 * SR)
    b = p['p']['release'] - int(0.2 * SR)
    return a, b


class Pairs:
    def __init__(self, pipes, clicks, rng):
        self.pipes = [p for p in pipes if sustain(p, p['y'])[1] - sustain(p, p['y'])[0] > SEG // 2]
        self.down = [c for c in clicks if c['kind'] == 'down']
        self.up = [c for c in clicks if c['kind'] == 'up']
        self.other = [c for c in clicks if c['kind'] not in ('down', 'up')]
        self.rng = rng

    def tone(self, p):
        a, b = sustain(p, p['y'])
        y = p['y'][a:b]
        r = self.rng
        if len(y) >= SEG:
            s = r.integers(0, len(y) - SEG + 1)
            return y[s:s + SEG].copy()
        reps = int(math.ceil(SEG / len(y))) + 1  # (short sustains: crossfaded repeats)
        out = np.zeros(SEG, np.float32)
        pos, n, f = 0, len(y), min(480, len(y) // 4)
        w = np.ones(n, np.float32)
        w[:f] = np.linspace(0, 1, f)
        w[-f:] = np.linspace(1, 0, f)
        while pos < SEG:
            m = min(n, SEG - pos)
            out[pos:pos + m] += (y * w)[:m]
            pos += n - f
        return out

    def click(self, pool):
        r = self.rng
        c = pool[r.integers(len(pool))]['y']
        g = 10 ** (r.uniform(-12, 6) / 20)
        # random tilt: a first-order low / high shelf
        if r.random() < 0.7:
            fc = r.uniform(150, 3000)
            kind = 'low' if r.random() < 0.5 else 'high'
            sos = butter(1, fc / (SR / 2), kind, output='sos')
            mix = r.uniform(-0.5, 0.5)
            c = c + mix * sosfilt(sos, c).astype(np.float32)
        return (c * g).astype(np.float32)

    def make(self):
        r = self.rng
        p = self.pipes[r.integers(len(self.pipes))]
        x = self.tone(p)
        env = np.zeros(SEG, np.float32)
        on = int(r.uniform(0.15, 0.45) * SEG)
        rise = int(r.uniform(0.01, 0.08) * SR)
        env[on:on + rise] = 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, rise))
        env[on + rise:] = 1.0
        has_rel = r.random() < 0.4
        if has_rel:
            off = int(r.uniform(0.6, 0.85) * SEG)
            dec = r.uniform(0.02, 0.15) * SR
            t = np.arange(SEG - off)
            env[off:] *= np.exp(-t / dec)
        clean = x * env
        # a chiff-like burst at the onset (it must stay)
        if r.random() < 0.8:
            n = int(r.uniform(0.005, 0.04) * SR)
            b = r.standard_normal(n).astype(np.float32)
            sos = butter(2, r.uniform(800, 6000) / (SR / 2), 'high', output='sos')
            b = sosfilt(sos, b).astype(np.float32) * np.hanning(n).astype(np.float32)
            lvl = np.sqrt(np.mean(x ** 2)) * 10 ** (r.uniform(-30, -8) / 20)
            clean[on:on + n] += b / (np.sqrt(np.mean(b ** 2)) + 1e-9) * lvl
        # the floor before the note: a little of the recording's own noise
        clean += r.standard_normal(SEG).astype(np.float32) * 10 ** (r.uniform(-90, -70) / 20)
        noisy = clean.copy()
        if r.random() < 0.85:  # (some crops without a click: they must pass unchanged)
            c = self.click(self.down if r.random() < 0.75 or not self.other else self.other)
            at = on + int(r.uniform(-0.03, 0.05) * SR) - int(np.argmax(np.abs(c[:int(0.3 * SR)])))
            noisy = add_at(noisy, c, at)
        if has_rel and r.random() < 0.8:
            c = self.click(self.up)
            at = off + int(r.uniform(-0.05, 0.02) * SR) - int(np.argmax(np.abs(c[:int(0.3 * SR)])))
            noisy = add_at(noisy, c, at)
        return noisy, clean


def add_at(x, c, at):
    x = x.copy()
    a, b = max(0, at), min(len(x), at + len(c))
    if b > a:
        x[a:b] += c[a - at:b - at]
    return x


# ---------------------------------------------------------------- model
WIN = None


def stft(x):
    global WIN
    if WIN is None or WIN.device != x.device:
        WIN = torch.hann_window(NFFT, device=x.device)
    return torch.stft(x, NFFT, HOP, window=WIN, return_complex=True, center=True)  # (B, F, T)


def istft(X, n):
    return torch.istft(X, NFFT, HOP, window=WIN, length=n, center=True)


NBANDS = 64


def band_matrix():
    """triangular bands, linear up to 1 kHz and logarithmic above (64 of them) -> (NBANDS, NB)"""
    f = np.linspace(0, SR / 2, NB)
    lo, hi = 0.0, SR / 2
    pts = np.concatenate([np.linspace(0, 1000, 17)[:-1], np.geomspace(1000, hi, NBANDS - 14)])
    M = np.zeros((NBANDS, NB), np.float32)
    for b in range(NBANDS):
        a = pts[max(0, b - 1)]
        c = pts[b]
        d = pts[min(len(pts) - 1, b + 1)]
        up = np.clip((f - a) / max(c - a, 1e-9), 0, 1) if b > 0 else (f <= c).astype(float)
        dn = np.clip((d - f) / max(d - c, 1e-9), 0, 1) if b < NBANDS - 1 else (f >= c).astype(float)
        M[b] = np.minimum(up, dn)
    M /= M.sum(0, keepdims=True) + 1e-9  # (each bin: weights over the bands summing to 1)
    return torch.tensor(M)


class DeepFilter(nn.Module):
    """per frame and bin: a gain (64 smooth bands, interpolated) and a small complex filter over the
    frames around it. Input: the log magnitude against the crop's own steady spectrum (a click stands
    out of it) and the log magnitude itself, seen by a 2-D convolution over frequency x time."""

    def __init__(self, hid=192):
        super().__init__()
        K = len(TAPS)
        self.register_buffer('bands', band_matrix())  # (NBANDS, NB)
        ch = 32
        self.enc = nn.Sequential(
            nn.Conv2d(2, ch, (5, 3), padding=(2, 1)), nn.GELU(),
            nn.Conv2d(ch, ch, (5, 3), stride=(2, 1), padding=(2, 1)), nn.GELU(),   # 513 -> 257
            nn.Conv2d(ch, ch, (5, 3), stride=(2, 1), padding=(2, 1)), nn.GELU(),   # -> 129
            nn.Conv2d(ch, ch, (5, 3), stride=(2, 1), padding=(2, 1)), nn.GELU(),   # -> 65
        )
        self.proj = nn.Linear(ch * 65, 256)
        self.gru = nn.GRU(256, hid, num_layers=2, batch_first=True, bidirectional=True)
        self.gain = nn.Linear(2 * hid, NBANDS)
        self.out = nn.Linear(2 * hid, NB * K * 2)
        for l in (self.gain, self.out):
            nn.init.zeros_(l.weight)
            nn.init.zeros_(l.bias)

    def features(self, X):
        lm = torch.log(X.abs() + 1e-5)
        rel = lm - lm.median(dim=2, keepdim=True).values  # against the crop's steady spectrum
        return torch.stack([rel / 4.0, (lm + 5.0) / 5.0], 1)  # (B, 2, F, T)

    def forward(self, X):
        B, Fq, T = X.shape
        e = self.enc(self.features(X))  # (B, ch, 65, T)
        h = self.proj(e.permute(0, 3, 1, 2).reshape(B, T, -1))
        h, _ = self.gru(torch.nn.functional.gelu(h))
        G = 2.0 * torch.sigmoid(self.gain(h))  # (B, T, NBANDS)
        G = (G @ self.bands).transpose(1, 2)  # (B, F, T)
        H = 0.05 * self.out(h).view(B, T, Fq, K_ := len(TAPS), 2)
        H = torch.complex(H[..., 0], H[..., 1]).permute(0, 2, 1, 3)
        Xp = F.pad(X, (2, 2))
        Y = G * X
        for k, d in enumerate(TAPS):
            Y = Y + H[..., k] * Xp[..., 2 + d:2 + d + T]
        return Y


def losses(y, c):
    # waveform L1 + multi-resolution log-magnitude (both the crack and the thump count)
    l = (y - c).abs().mean() * 10
    for n, h in ((256, 64), (1024, 256), (4096, 1024)):
        w = torch.hann_window(n, device=y.device)
        Y = torch.stft(y, n, h, window=w, return_complex=True).abs()
        C = torch.stft(c, n, h, window=w, return_complex=True).abs()
        l = l + (torch.log(Y + 1e-5) - torch.log(C + 1e-5)).abs().mean() * 0.1 + (Y - C).abs().mean()
    return l


def train_loss(y, x, c):
    """crops with a click: what is left of it against what was there (dB per crop, so a quiet click
    counts as much as a loud one), in the waveform and in the spectrum. Crops without one: a mild
    penalty that only bites when the model changes them by more than about -40 dB. Plus a little of
    the spectral loss."""
    s = (c ** 2).sum(1)
    e0 = ((x - c) ** 2).sum(1)
    e1 = ((y - c) ** 2).sum(1)
    has = e0 > 1e-6 * s
    l = 0.0
    if has.any():
        fl = 1e-7 * s[has]
        l = l + (10 * torch.log10((e1[has] + fl) / (e0[has] + fl))).mean()
        w = torch.hann_window(1024, device=y.device)
        R1 = torch.stft((y - c)[has], 1024, 256, window=w, return_complex=True).abs() ** 2
        R0 = torch.stft((x - c)[has], 1024, 256, window=w, return_complex=True).abs() ** 2
        l = l + 0.5 * (10 * torch.log10((R1.mean((1, 2)) + 1e-12) / (R0.mean((1, 2)) + 1e-12))).mean()
    if (~has).any():
        fl = 1e-4 * s[~has]
        l = l + 0.1 * (10 * torch.log10((e1[~has] + fl) / fl)).mean()
    return l + 0.05 * losses(y, c)


def run_model(model, x):
    X = stft(x)
    return istft(model(X), x.shape[-1])


def sdr_gain(x, y, c):
    """median SDR gain (dB) over the pairs that hold a click; pairs without one would count a tiny
    change as a huge loss (their input error is ~0): they are measured apart, in score()"""
    e0 = ((x - c) ** 2).sum(1)
    e1 = ((y - c) ** 2).sum(1)
    s = (c ** 2).sum(1)
    has = e0 > 1e-6 * s
    g = 10 * torch.log10((e0[has] + 1e-12) / (e1[has] + 1e-12))
    return float(torch.median(g)) if len(g) else 0.0


def score(model, x, c):
    with torch.no_grad():
        y = torch.cat([run_model(model, x[i:i + 8]) for i in range(0, len(x), 8)])
    e0 = ((x - c) ** 2).sum(1)
    s = (c ** 2).sum(1)
    has = e0 > 1e-6 * s
    ch = 10 * torch.log10(((y - x) ** 2).sum(1)[~has] / s[~has])  # how much a click-free crop changes
    return dict(sdr_gain_median_db=sdr_gain(x, y, c), with_click=int(has.sum()),
                clean_change_db_median=float(torch.median(ch)) if len(ch) else None, without_click=int((~has).sum()))


# ---------------------------------------------------------------- train
def train(args):
    torch.set_num_threads(args.threads)
    lib, out = Path(args.lib).resolve(), Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    pipes, clicks = load_lib(lib), load_clicks(lib)
    rnd = random.Random(7)
    names = sorted(c['name'] for c in clicks)
    rnd.shuffle(names)
    held_clicks = set(names[:len(names) // 5])
    # (--final: every pipe and every click file to learn from; the held-out numbers are then seen data)
    tr = Pairs([p for p in pipes if args.final or not p['held']],
               [c for c in clicks if args.final or c['name'] not in held_clicks], np.random.default_rng(1))
    va = Pairs([p for p in pipes if p['held']], [c for c in clicks if c['name'] in held_clicks],
               np.random.default_rng(2))
    val = [va.make() for _ in range(48)]
    vx = torch.tensor(np.stack([v[0] for v in val]))
    vc = torch.tensor(np.stack([v[1] for v in val]))
    model = DeepFilter()
    opt = torch.optim.AdamW(model.parameters(), lr=args.lr, weight_decay=1e-4)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, max_lr=args.lr, total_steps=args.steps, pct_start=max(0.05, 5.0 / args.steps))
    print(f'{sum(p.numel() for p in model.parameters()) / 1e6:.2f} M parameters; train pipes {len(tr.pipes)}, '
          f'held-out pipes {len(va.pipes)} (every {HOLD_EVERY}th of each stop), clicks {len(clicks) - len(held_clicks)} / {len(held_clicks)}',
          flush=True)

    def evaluate():
        model.eval()
        with torch.no_grad():
            y = torch.cat([run_model(model, vx[i:i + 8]) for i in range(0, len(vx), 8)])
        model.train()
        return sdr_gain(vx, y, vc), float(losses(y, vc))

    t0 = time.time()
    best = -1e9
    log = []
    for step in range(1, args.steps + 1):
        batch = [tr.make() for _ in range(args.batch)]
        x = torch.tensor(np.stack([b[0] for b in batch]))
        c = torch.tensor(np.stack([b[1] for b in batch]))
        y = run_model(model, x)
        loss = train_loss(y, x, c)
        opt.zero_grad()
        loss.backward()
        nn.utils.clip_grad_norm_(model.parameters(), 5.0)
        opt.step()
        sched.step()
        if step % args.every == 0 or step == args.steps:
            gain, vl = evaluate()
            log.append(dict(step=step, loss=float(loss), val_loss=vl, val_sdr_gain_db=gain, secs=time.time() - t0))
            print(f'step {step:5d}  loss {float(loss):.4f}  held-out: loss {vl:.4f}, SDR +{gain:.2f} dB  '
                  f'({time.time() - t0:.0f} s)', flush=True)
            if gain > best:
                best = gain
                torch.save(model.state_dict(), out / 'model.pt')
            json.dump(log, open(out / 'train_log.json', 'w'), indent=1)
            torch.save(model.state_dict(), out / 'model_last.pt')
    # a few held-out pairs to listen to
    model.load_state_dict(torch.load(out / 'model.pt'))
    model.eval()
    with torch.no_grad():
        y = run_model(model, vx[:8]).numpy()
    gap = np.zeros(int(0.4 * SR), np.float32)
    ab = []
    for i in range(8):
        ab += [vx[i].numpy(), gap, y[i], gap, vc[i].numpy(), gap, gap]
    sf.write(out / 'heldout_noisy_model_clean.wav', np.concatenate(ab), SR, subtype='PCM_16')
    print(f'best held-out SDR gain {best:.2f} dB -> {out / "model.pt"}')


# ---------------------------------------------------------------- apply
def windows(n, onset, release, ls=None, le=None):
    w = np.zeros(n, np.float32)
    a0, a1 = 0, min(n, onset + int(DOWN_AFTER * SR))
    b0, b1 = max(0, release - int(UP_BEFORE * SR)), n
    if ls is not None:
        a1 = min(a1, ls - LOOP_GUARD)
    if le is not None:
        b0 = max(b0, le + LOOP_GUARD)
    f = int(FADE * SR)
    for s, e, fade_in, fade_out in ((a0, a1, False, True), (b0, b1, True, False)):
        if e <= s:
            continue
        w[s:e] = 1.0
        if fade_out:
            m = min(f, e - s)
            w[e - m:e] = np.linspace(1, 0, m)
        if fade_in:
            m = min(f, e - s)
            w[s:s + m] = np.linspace(0, 1, m)
    return w


def apply(args):
    sys.path.insert(0, str(Path(__file__).resolve().parent))  # (next to declick_pipes.py)
    import declick_pipes as ar  # the AR prototype, for the comparison
    torch.set_num_threads(args.threads)
    lib, out = Path(args.lib).resolve(), Path(args.out).resolve()
    if out == lib or lib in out.parents:
        raise SystemExit('--out must be outside the sample library')
    out.mkdir(parents=True, exist_ok=True)
    model = DeepFilter()
    model.load_state_dict(torch.load(args.model))
    model.eval()
    meta = json.load(open(lib / 'rysum_samples.json', encoding='utf-8'))
    new_lib = None
    if args.write_lib:
        # a whole new library: everything copied (rysum_samples.json, noise, irs, ...), then each pipe's
        # file replaced by its declicked version in the same format; the original stays untouched
        import shutil
        new_lib = Path(args.write_lib).resolve()
        if new_lib == lib or lib in new_lib.parents or new_lib.exists():
            raise SystemExit('--write-lib must be a new folder outside the sample library')
        shutil.copytree(lib, new_lib)
        args.all = True
    from scipy.signal import butter as bt
    sos_hi = bt(4, ar.SPLIT_HZ / (SR / 2), 'highpass', output='sos')
    sos_lo = bt(4, 200 / (SR / 2), 'lowpass', output='sos')
    rows, ab = [], []
    for st in meta['stops']:
        pipes = [p for p in st['pipes'] if (lib / p['file']).exists()]
        pick = pipes if args.all else [pipes[i] for i in sorted({0, len(pipes) // 3, 2 * len(pipes) // 3, len(pipes) - 1})]
        (out / st['id']).mkdir(exist_ok=True)
        for p in pick:
            y, _ = sf.read(lib / p['file'], dtype='float64')
            if y.ndim > 1:
                y = y.mean(1)
            on, rel, ls, le = p['onset'], p['release'], p.get('loop_start'), p.get('loop_end')
            with torch.no_grad():
                m = run_model(model, torch.tensor(y, dtype=torch.float32)[None])[0].double().numpy()
            w = windows(len(y), on, rel, ls, le).astype(np.float64)
            dl = y + w * (m - y)
            arc, warc, _ = ar.declick(y, SR, on, rel, ls, le)
            # the hybrid: the AR repair takes the crack, then the learned filter the thump
            with torch.no_grad():
                m2 = run_model(model, torch.tensor(arc, dtype=torch.float32)[None])[0].double().numpy()
            hy = arc + w * (m2 - arc)
            stem = Path(p['file']).stem
            if new_lib is not None:
                info = sf.info(lib / p['file'])
                peak = float(np.max(np.abs(hy)))
                if peak > 0.999:
                    print(f"  {p['file']}: peak {peak:.3f}, clipped", flush=True)
                z = np.clip(hy, -1.0, 1.0)
                sf.write(new_lib / p['file'], z if info.channels == 1 else np.repeat(z[:, None], info.channels, 1),
                         info.samplerate, subtype=info.subtype)
            # (the versions side by side to listen to; with a new library only its declicked files)
            for tag, z in (('before', y), ('learned', dl), ('ar', arc), ('hybrid', hy), ('removed_hybrid', y - hy)):
                if new_lib is None:
                    sf.write(out / st['id'] / f'{stem}_{tag}.wav', z, SR, subtype='PCM_16')
            # measures: spikes in the windows (as the AR report); the low band (thump) in the first 0.5 s
            # after the onset; the high band of the attack outside spike frames (dulling); the loop untouched
            wf = warc[::int(ar.FRAME * SR)] > 0.5

            def spike_count(x):
                o = ar.spikes(x, SR, sos_hi)
                k = wf[:len(o)]
                return int(np.sum((o[:len(k)] > ar.OVER_DB) & k))

            att = slice(on, min(len(y), on + int(0.5 * SR)))

            def low_db(x):
                return ar.db(sosfilt(sos_lo, x)[att])

            def hi_attack_db(x):
                h = sosfilt(sos_hi, x)[on:on + int(0.12 * SR)]
                return ar.db(h)
            rows.append(dict(stop=st['id'], pipe=p['name'], held_out=(pipes.index(p) % HOLD_EVERY) == HOLD_EVERY - 1,
                             spikes=[spike_count(z) for z in (y, arc, dl, hy)],
                             low_0_500ms_db=[round(float(low_db(z)), 1) for z in (y, arc, dl, hy)],
                             attack_hi_db=[round(float(hi_attack_db(z)), 1) for z in (y, arc, dl, hy)],
                             loop_unchanged=ls is None or bool(np.array_equal(hy[ls:le], y[ls:le]) and np.array_equal(dl[ls:le], y[ls:le])),
                             length_same=len(dl) == len(y) == len(hy)))
            s1, s2 = np.zeros(int(0.35 * SR)), np.zeros(int(0.9 * SR))
            a_ = slice(0, min(len(y), on + int(0.8 * SR)))
            r_ = slice(max(0, rel - int(0.3 * SR)), len(y))
            ab += [y[a_], s1, arc[a_], s1, dl[a_], s1, hy[a_], s2, y[r_], s1, arc[r_], s1, dl[r_], s1, hy[r_], s2]
        print(f"{st['id']}: {len(pick)} pipes", flush=True)
    sf.write(out / 'AB_before_ar_learned_hybrid.wav', np.concatenate(ab), SR, subtype='PCM_16')
    json.dump(rows, open(out / 'report.json', 'w', encoding='utf-8'), indent=1)
    print('                      spikes: before AR learned hybrid | low band 0-0.5 s dB | attack >2 kHz dB')
    for r in rows:
        print(f"  {r['stop']:13s} {r['pipe']:5s}{'*' if r['held_out'] else ' '} {str(r['spikes']):18s} "
              f"{str(r['low_0_500ms_db']):30s} {str(r['attack_hi_db']):30s} loop {r['loop_unchanged']}, "
              f"length {r['length_same']}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    t = sub.add_parser('train')
    t.add_argument('--lib', required=True)
    t.add_argument('--out', required=True)
    t.add_argument('--steps', type=int, default=3000)
    t.add_argument('--batch', type=int, default=16)
    t.add_argument('--lr', type=float, default=1e-3)
    t.add_argument('--every', type=int, default=100)
    t.add_argument('--threads', type=int, default=6)
    t.add_argument('--final', action='store_true', help='train on all pipes and clicks (no held-out data)')
    e = sub.add_parser('score')
    e.add_argument('--lib', required=True)
    e.add_argument('--model', required=True)
    a = sub.add_parser('apply')
    a.add_argument('--lib', required=True)
    a.add_argument('--model', required=True)
    a.add_argument('--out', required=True)
    a.add_argument('--all', action='store_true')
    a.add_argument('--write-lib', help='a new sample library: a copy of --lib with every pipe declicked (hybrid)')
    a.add_argument('--threads', type=int, default=6)
    args = ap.parse_args()
    if args.cmd == 'score':
        lib = Path(args.lib).resolve()
        pipes, clicks = load_lib(lib), load_clicks(lib)
        rnd = random.Random(7)
        names = sorted(c['name'] for c in clicks)
        rnd.shuffle(names)
        held = set(names[:len(names) // 5])
        m = DeepFilter()
        m.load_state_dict(torch.load(args.model))
        m.eval()
        P = {True: [p for p in pipes if p['held']], False: [p for p in pipes if not p['held']]}
        C = {True: [c for c in clicks if c['name'] in held], False: [c for c in clicks if c['name'] not in held]}
        for hp, hc, name in ((False, False, 'seen pipes, seen clicks'), (True, False, 'new pipes, seen clicks'),
                             (False, True, 'seen pipes, new clicks'), (True, True, 'new pipes, new clicks')):
            va = Pairs(P[hp], C[hc], np.random.default_rng(2))
            val = [va.make() for _ in range(64)]
            x = torch.tensor(np.stack([v[0] for v in val]))
            c = torch.tensor(np.stack([v[1] for v in val]))
            print(f'{name:24s}', json.dumps(score(m, x, c)), flush=True)
        return
    train(args) if args.cmd == 'train' else apply(args)


if __name__ == '__main__':
    main()
