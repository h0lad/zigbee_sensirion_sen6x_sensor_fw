"""Offline SEN66 event experiment. Run with Python 3 and NumPy, no device required."""

import sys

import numpy as np
from numpy.lib.stride_tricks import sliding_window_view

DAY = 86400
BLOCK = 300
# Synthetic changes in units of local background standard deviation.
# Columns represent VOC, water vapour, fine particles, coarse particles and CO2.
EVENTS = [
    ("short", 3600, 8, 2, [10, 0, 0, 0, 0]),
    ("humidity", 7200, 600, 150, [0, 12, 0, 0, 0]),
    ("mixed", 10800, 300, 30, [6, 3, 10, 4, 0]),
    ("dust", 14400, 60, 10, [0, 0, 2, 8, 0]),
    ("slow", 18000, 1200, 480, [0, 0, 0, 0, 12]),
    ("weak", 21600, 10, 2, [3, 0, 0, 0, 0]),
]
MOVE = 28800


def trace(seed, ratio):
    rng = np.random.default_rng(seed)
    t = np.arange(2 * DAY)
    # Correlated noise, unit variance. The second room has a different noise level.
    x = rng.standard_normal((len(t) + 4, 5))
    x = sliding_window_view(x, 5, axis=0).sum(axis=-1) / np.sqrt(5)
    x[DAY + MOVE :] = ratio * x[DAY + MOVE :] + [18, -20, 14, 5, -12]
    # Include activity during learning and repeat at the same local SNR after moving.
    for offset, scale in [(0, 1), (DAY, 1), (DAY + MOVE, ratio)]:
        for _, when, duration, rise, amplitude in EVENTS:
            age = t - offset - when
            pulse = np.clip(np.minimum(age + 1, duration - age) / rise, 0, 1)
            x += scale * pulse[:, None] * amplitude
    x[::3701] += 50  # isolated glitches
    x[:, 3] = np.round(x[:, 3] / 2) * 2
    return x


def scores(x, width, adapt):
    # Causal median of three, then adjacent moving means ending at t.
    y = np.median(sliding_window_view(x, 3, axis=0), axis=-1)
    sums = np.vstack([np.zeros(x.shape[1]), y.cumsum(axis=0)])
    delta = np.zeros_like(x)
    delta[2 * width + 1 :] = (
        abs(sums[2 * width :] - 2 * sums[width:-width] + sums[: -2 * width]) / width
    )
    peaks = delta.reshape(-1, BLOCK, x.shape[1]).max(axis=1)
    history = sliding_window_view(peaks, DAY // BLOCK, axis=0)[:-1]
    typical = np.median(history, axis=-1)
    if adapt:
        recent = np.median(history[..., -7:], axis=-1)
        typical = np.clip(typical, recent / 1.15, recent * 1.15)
    scale = np.maximum(typical, [1e-9, 1e-9, 1e-9, 2 / width, 1e-9]).repeat(
        BLOCK, axis=0
    )
    return (delta[DAY:] / scale).max(axis=1)


def evaluate(score, threshold):
    hits = score > threshold
    quiet = np.ones(DAY, dtype=bool)
    quiet[MOVE : MOVE + 3600] = False
    delays = []
    for offset in (0, MOVE):
        for _, when, duration, *_ in EVENTS:
            start = offset + when
            quiet[start : start + duration + 360] = False
            found = np.flatnonzero(hits[start : start + duration])
            delays.append(found[0] if found.size else np.nan)
    # Count distinct quiet-period triggers with a 60 s merge gap.
    times = np.flatnonzero(hits & quiet)
    false = int(bool(times.size)) + (np.diff(times) > 60).sum()
    transition = np.flatnonzero(hits[MOVE : MOVE + 3600])
    return delays, false, transition[-1] if transition.size else -1


def main():
    results = {}
    validate = "--validate" in sys.argv
    for seed in range(100, 120) if validate else range(20):
        x = trace(seed, 0.5 if validate and seed % 2 else 2)
        for adapt in (False, True):
            fast, medium, slow = [scores(x, w, adapt) for w in (3, 30, 180)]
            for label, score in [
                ("fast", fast),
                ("multi", np.maximum.reduce([fast, medium, slow])),
            ]:
                for threshold in (2.7,) if validate else (2.1, 2.4, 2.7, 3.0, 3.3):
                    key = (label, adapt, threshold)
                    results.setdefault(key, []).append(evaluate(score, threshold))
    print(
        "mode,adapt,factor,hits_before,hits_after,quiet_triggers,last_move_s,"
        "hits_by_type,median_delay_s"
    )
    for key, rows in results.items():
        delays, false, last = zip(*rows)
        a = np.array(delays).reshape(-1, 2, len(EVENTS))
        hits = np.isfinite(a)
        print(
            *key,
            *hits.sum(axis=(0, 2)),
            sum(false),
            int(np.median(last)),
            hits.sum(axis=(0, 1)),
            np.nanmedian(a),
            sep=",",
        )


if __name__ == "__main__":
    main()
