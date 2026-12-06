#!/usr/bin/env python3
"""AutoDeEss vs FabFilter Pro-DS and iZotope RX 11 De-ess, on dry vocals.

  bench_deess.py <sources dir> <out dir> <AutoDeEssTest binary>

For each vocal: AutoDeEss at 35 % (default) and 70 %. Pro-DS (Single Vocal, Wide Band and Split Band) and RX 11
De-ess (Classic) have their threshold bisected so they take the esses down exactly as much as AutoDeEss at 35 %.
Then the question is: same job, how much else got hurt?

Metrics (frames of 1024, hop 512, on the mid; esses = the 10 % of voiced frames of the DRY with the highest
4.5-12 kHz / 200-3000 Hz ratio):
  ess_cut_db     4.5-12 kHz energy change in the ess frames (the job; negative)
  dulling_db     3-12 kHz energy change in every other voiced frame (the damage: air and brightness lost)
  lisp_db        2-4.5 kHz energy change in the ess frames (cutting below the ess: what makes a lisp)
  body_db        200-3000 Hz change overall
  loud_db        K-weighted loudness change
Level-matched A/B WAVs (K-weighted) go to <out>/<source>/. Writes <out>/benchmark.json.
"""
import json, os, subprocess, sys
import numpy as np, soundfile as sf
from scipy import signal
import pedalboard as pb

PRODS = "/Library/Audio/Plug-Ins/VST3/FabFilter Pro-DS.vst3"
RXDE = "/Library/Audio/Plug-Ins/VST3/RX 11 De-ess.vst3"


def kweight(x, sr):
    # approximate K-weighting: 2nd-order high-pass at 38 Hz, then a +4 dB shelf above ~1.5 kHz
    hs = signal.lfilter(*signal.iirfilter(2, 38 / (sr / 2), btype="high", ftype="butter"), x, axis=0)
    b1, a1 = signal.iirfilter(1, 1500 / (sr / 2), btype="high", ftype="butter")
    return hs + (10 ** (4 / 20) - 1) * signal.lfilter(b1, a1, hs, axis=0)


def loud_db(x, sr):
    y = kweight(x, sr)
    return 10 * np.log10(np.mean(y ** 2) + 1e-20)


def band_frames(m, sr, lo, hi):
    f, t, Z = signal.stft(m, sr, nperseg=1024, noverlap=512)
    sel = (f >= lo) & (f < hi)
    return np.sum(np.abs(Z[sel]) ** 2, axis=0)


def masks(dry, sr):
    m = dry.mean(axis=1)
    hi = band_frames(m, sr, 4500, 12000)
    body = band_frames(m, sr, 200, 3000)
    tot = band_frames(m, sr, 100, 16000)
    voiced = tot > tot.max() * 10 ** (-45 / 10)
    ratio = hi / (body + 1e-12)
    thr = np.quantile(ratio[voiced], 0.90)
    ess = voiced & (ratio >= thr)
    return ess, voiced & ~ess


def measure(dry, wet, sr, ess, other):
    n = min(len(dry), len(wet)); dry, wet = dry[:n], wet[:n]
    md, mw = dry.mean(axis=1), wet.mean(axis=1)
    def chg(lo, hi, sel):
        a = band_frames(md, sr, lo, hi); b = band_frames(mw, sr, lo, hi)
        k = min(len(a), len(sel)); s = sel[:k]
        return 10 * np.log10((b[:k][s].sum() + 1e-20) / (a[:k][s].sum() + 1e-20))
    allf = np.ones_like(ess)
    return {
        "ess_cut_db": round(chg(4500, 12000, ess), 2),
        "dulling_db": round(chg(3000, 12000, other), 2),
        "lisp_db": round(chg(2000, 4500, ess), 2),
        "body_db": round(chg(200, 3000, allf), 2),
        "loud_db": round(loud_db(wet, sr) - loud_db(dry, sr), 2),
    }


def run_plugin(plugin, x, sr):
    plugin.reset()
    y = plugin(x.T.astype(np.float32), sr, reset=True).T
    return y


def bisect(make, dry, sr, ess, other, target, lo, hi, iters=12):
    best = None
    for _ in range(iters):
        mid = 0.5 * (lo + hi)
        y = make(mid)
        r = measure(dry, y, sr, ess, other)
        best = (mid, y, r)
        if r["ess_cut_db"] < target: lo = mid    # cutting too much: raise the threshold
        else: hi = mid
    return best


def main():
    src_dir, out_dir, exe = sys.argv[1:4]
    os.makedirs(out_dir, exist_ok=True)
    prods = pb.load_plugin(PRODS)
    rx = pb.load_plugin(RXDE)
    results = {}
    for fn in sorted(os.listdir(src_dir)):
        if not fn.lower().endswith(".wav"): continue
        base = os.path.splitext(fn)[0]
        short = base[:40]
        dry, sr = sf.read(os.path.join(src_dir, fn), always_2d=True)
        if dry.shape[1] == 1: dry = np.repeat(dry, 2, axis=1)
        ess, other = masks(dry, sr)
        res = {}; wavs = {"0 dry": dry}
        for amt in (35, 70):
            o = os.path.join(out_dir, "_tmp.wav")
            subprocess.run([exe, "render", os.path.join(src_dir, fn), o, str(amt)], check=True, capture_output=True)
            y, _ = sf.read(o, always_2d=True)
            res[f"AutoDeEss {amt}%"] = measure(dry, y, sr, ess, other)
            wavs[f"1 AutoDeEss {amt}%"] = y
        target = res["AutoDeEss 35%"]["ess_cut_db"]

        def prods_make(band):
            def f(th):
                prods.mode = "Single Vocal"; prods.band_processing = band; prods.range = 12.0
                prods.threshold = th
                return run_plugin(prods, dry, sr)
            return f
        for band, label in (("Wide Band", "2 Pro-DS wide"), ("Split Band", "2 Pro-DS split")):
            th, y, r = bisect(prods_make(band), dry, sr, ess, other, target, -60.0, 0.0)
            r["setting"] = f"threshold {th:.1f} dB, range 12"; res[label[2:]] = r; wavs[label] = y

        def rx_make(th):
            rx.algorithm = "Classic De-ess"; rx.threshold = th
            return run_plugin(rx, dry, sr)
        th, y, r = bisect(rx_make, dry, sr, ess, other, target, -60.0, 0.0)
        r["setting"] = f"threshold {th:.1f}"; res["RX 11 De-ess"] = r; wavs["3 RX 11 De-ess"] = y

        results[short] = res
        d = os.path.join(out_dir, short); os.makedirs(d, exist_ok=True)
        ref = loud_db(dry, sr)
        for name, y in wavs.items():
            g = 10 ** ((ref - loud_db(y, sr)) / 20)
            sf.write(os.path.join(d, name + ".wav"), y * g, sr, subtype="FLOAT")
        print(short, json.dumps(res, indent=1), flush=True)
    if os.path.exists(os.path.join(out_dir, "_tmp.wav")): os.remove(os.path.join(out_dir, "_tmp.wav"))
    with open(os.path.join(out_dir, "benchmark.json"), "w") as f:
        json.dump(results, f, indent=1)


if __name__ == "__main__":
    main()
