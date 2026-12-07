"""Compare the plug-in's output with StemStretch's Python reference on the same source.

    python tools/compare.py <source.wav> <plugin_out.wav> <stretch> <width> <window>
                            [--multires] [--focus F --tonic N --minor] [--stemstretch <StemStretch repo>]

Renders the reference with StemStretch's stretch.py with the same settings (classic by
default: one window, no focus; --multires for its three bands; --focus for key focus on
--tonic, 0 = C, major unless --minor) and prints, for both: loudness against the source section they
read, stereo correlation, and how closely their long-term spectra match (correlation of
1/3-octave band levels, and the largest band difference in dB). The two use different
random phases, so the waveforms differ; the statistics should not.
"""

import argparse
import sys
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf


def band_levels(x, sr):
    m = x.mean(axis=1)
    n = 1 << 15
    hops = range(0, len(m) - n, n // 2)
    spec = np.zeros(n // 2 + 1)
    win = np.hanning(n)
    for h in hops:
        spec += np.abs(np.fft.rfft(m[h:h + n] * win)) ** 2
    f = np.fft.rfftfreq(n, 1 / sr)
    edges = 40 * 2 ** (np.arange(0, 28) / 3)  # 40 Hz .. ~20 kHz, 1/3 octave
    out = []
    for lo, hi in zip(edges[:-1], edges[1:]):
        sel = (f >= lo) & (f < hi)
        out.append(10 * np.log10(spec[sel].sum() + 1e-20))
    return np.array(out), edges


def stats(name, y, src_section, sr):
    trim = y[int(2 * sr):len(y) - int(2 * sr)]  # skip the fade in
    rms = 10 * np.log10(np.mean(trim ** 2) + 1e-20)
    ref = 10 * np.log10(np.mean(src_section ** 2) + 1e-20)
    corr = np.corrcoef(trim[:, 0], trim[:, 1])[0, 1]
    print(f"{name:10s} level {rms:6.2f} dB (source section {ref:6.2f} dB, diff {rms - ref:+.2f})  L/R corr {corr:5.2f}")
    return band_levels(trim, sr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source")
    ap.add_argument("plugin_out")
    ap.add_argument("stretch", type=float)
    ap.add_argument("width", type=float)
    ap.add_argument("window", type=float)
    ap.add_argument("--multires", action="store_true")
    ap.add_argument("--focus", type=float, default=0.0)
    ap.add_argument("--tonic", type=int, default=0)
    ap.add_argument("--minor", action="store_true")
    ap.add_argument("--stemstretch", default=str(Path(__file__).resolve().parents[2] / "StemStretch"))
    a = ap.parse_args()
    sys.path.insert(0, a.stemstretch)
    import stretch as st

    src, sr = sf.read(a.source, dtype="float32", always_2d=True)
    out, sr2 = sf.read(a.plugin_out, dtype="float32", always_2d=True)
    assert sr == sr2, "sample rates differ"
    read = len(out) / a.stretch
    section = src[:int(read)]

    with tempfile.TemporaryDirectory() as tmp:
        ref_path = Path(tmp) / "ref.ogg"
        s = st.StretchSettings(stretch=a.stretch, multires=a.multires, window=a.window, width=a.width, focus=a.focus,
                               focus_mode="key", fade=0.5)
        st.render(section, sr, s, ref_path, key=(a.tonic, "minor" if a.minor else "major"))
        ref, _ = sf.read(str(ref_path), dtype="float32", always_2d=True)

    pb, edges = stats("plug-in", out, section, sr)
    rb, _ = stats("reference", ref, section, sr)
    sb, _ = band_levels(section, sr)
    d = pb - rb
    print(f"1/3-octave spectra: plug-in vs reference corr {np.corrcoef(pb, rb)[0, 1]:.4f}, "
          f"max diff {np.abs(d - d.mean()).max():.2f} dB at {edges[np.argmax(np.abs(d - d.mean()))]:.0f} Hz, below 12 kHz {np.abs((d - d.mean())[edges[:-1] < 12000]).max():.2f} dB; plug-in vs source corr {np.corrcoef(pb, sb)[0, 1]:.4f}")


if __name__ == "__main__":
    main()
