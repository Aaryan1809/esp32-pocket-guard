"""Compare ways of turning raw Wi-Fi CSI packets into one "how different is this?" number.

Used while designing the movement sensor. The input is the text printed by the "motion dump"
command in the "Levels 2-5" commit of this repository (the current firmware no longer has it):
one packet per line as  sig_mode,rate,bandwidth,first_word_invalid,<128 bytes as hex>

    python tools/analyse-csi.py capture.csv
"""
import collections
import math
import statistics as st
import sys

rows = []
for line in open(sys.argv[1]):
    p = line.strip().split(",")
    if len(p) != 5:
        continue
    meta = tuple(int(x) for x in p[:4])
    b = bytes.fromhex(p[4])
    s = [x - 256 if x > 127 else x for x in b]  # signed (imaginary, real) pairs
    amp = [math.hypot(s[2 * k], s[2 * k + 1]) for k in range(64)]
    rows.append((meta, amp))

print("packets", len(rows))
print("types (sig_mode, rate, bandwidth, first_invalid):", collections.Counter(r[0] for r in rows).most_common(8))
mean_bin = [st.mean(r[1][k] for r in rows) for k in range(64)]
print("mean amplitude per bin:", " ".join(str(round(x)) for x in mean_bin))


def norm(a, bins):
    m = sum(a[k] for k in bins) / len(bins) or 1
    return [a[k] / m for k in bins]


def score(bins, label):
    """How much the signal shape varies in a capture, using only the chosen frequency bins."""
    vs = [norm(r[1], bins) for r in rows]
    consecutive = [st.mean(abs(x - y) for x, y in zip(vs[i], vs[i - 1])) for i in range(1, len(vs))]
    median = [st.median(v[k] for v in vs) for k in range(len(bins))]
    from_median = [st.mean(abs(x - y) for x, y in zip(v, median)) for v in vs]
    print(f"{label:28s} consecutive diff {st.mean(consecutive):.3f}   diff from median shape {st.mean(from_median):.3f}")


score([k for k in range(64) if mean_bin[k] > 0], "all non-zero bins")
score(list(range(6, 32)) + list(range(33, 59)), "bins 6-31 and 33-58")
strong = [k for k in range(64) if mean_bin[k] > 0.35 * max(mean_bin)]
score(strong, f"strong bins ({len(strong)})")
