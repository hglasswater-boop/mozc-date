"""Fit a linear reranker; no model training, runtime code or user data."""
from hashlib import sha256
import json
import math
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
MODEL = "29c223d4c23327b80fd13ebb5ab2555057a46317997d5da391584ffbef0db673"
TEST = "b89606326386e143fb4de96135a89437d93aacea2f3f3cd3f1d033021c6e5f86"
BASE = [0.7064160578362708, 0.4139756075554477, 0.779017602540704,
        0.4475490204295424, -0.05829572315158921, -0.015753953457128714,
        -0.15588764246732006]


def dot(w, x):
    return sum(a*b for a, b in zip(w, x))


def choose(features, weights, margin):
    scores = [dot(weights, x) for x in features]
    best, second = sorted(range(len(scores)), key=scores.__getitem__, reverse=True)[:2]
    return best if (features[best][2] > 0 and
                    scores[best] - scores[second] >= margin) else 0


def rows(exe, model, name):
    data = (ROOT / (name + ".tsv")).read_text(encoding="utf-8")
    if name == "holdout" and sha256(data.encode()).hexdigest() != TEST:
        raise ValueError("changed holdout")
    raw = subprocess.check_output([exe, model], input=data, text=True, encoding="utf-8")
    result = []
    for row, line in zip(data.splitlines(), raw.splitlines(), strict=True):
        left, reading, gold, *words = row.split("\t")
        *a, old = line.split()
        values = list(map(float, a))
        assert all(map(math.isfinite, values)) and len(values) == len(words)*4
        fs = []
        for i, word in enumerate(words):
            r, u, b, v = (values[i*4+k]-values[k] for k in range(4))
            fs.append((r/4, u/3, (r-b)/4, (u-v)/3, math.log1p(i)/2,
                       (len(word)-len(words[0]))/3,
                       float(word == reading)-float(words[0] == reading)))
        assert choose(fs, BASE, .30) == int(old), (name, len(result))
        labels = [w in gold.split("|") for w in words]
        result.append((reading, fs, labels, int(old)))
    return result


def fit(train, penalty):
    # L2-regularized listwise cross entropy; sum all accepted alternatives.
    w = [0.] * len(BASE)
    for _ in range(800):
        gradient = [penalty * x for x in w]
        for _, fs, labels, _ in train:
            assert any(labels)
            scores = [dot(w, x) for x in fs]
            exps = [math.exp(s - max(scores)) for s in scores]
            z = sum(exps)
            pos = sum(e for e, ok in zip(exps, labels) if ok)
            for x, e, ok in zip(fs, exps, labels):
                delta = (e/z - (e/pos if ok else 0)) / len(train)
                for j, a in enumerate(x):
                    gradient[j] += delta * a
        w = [a - .15 * g for a, g in zip(w, gradient)]
    return w


def metrics(data, w, margin):
    before = after = wins = losses = coverage = 0
    for _, fs, labels, old in data:
        a, b = labels[old], labels[choose(fs, w, margin)]
        before += a
        after += b
        wins += b and not a
        losses += a and not b
        coverage += any(labels)
    return before, after, wins, losses, coverage, len(data)


def main(exe, model):
    if sha256(Path(model).read_bytes()).hexdigest() != MODEL:
        raise ValueError("model mismatch")
    train, dev = (rows(exe, model, split) for split in ("train", "dev"))
    seen = {r[0] for r in train + dev}
    assert not {r[0] for r in train}.intersection(r[0] for r in dev)
    candidates = []
    thresholds = []
    for penalty in (None, .04, .12, .36):
        w = BASE if penalty is None else fit(train, penalty)
        for margin in (.30, .15, .45, .60):
            m = metrics(dev, w, margin)
            print("dev", penalty, margin, m)
            # Compare two pre-specified challengers. Minimize regressions
            # first, then maximize total hits; never use test for selection.
            if penalty is not None:
                candidates.append((-m[3], m[1], w, margin, penalty))
            elif margin != .30:
                thresholds.append((-m[3], m[1], margin))
    _, _, w, margin, penalty = max(candidates, key=lambda row: row[:2])
    _, _, threshold = max(thresholds, key=lambda row: row[:2])
    print("frozen threshold-only", threshold)
    print("frozen challenger", json.dumps(dict(weights=w, margin=margin, l2=penalty)))
    print("train", metrics(train, w, margin))
    print("dev", metrics(dev, w, margin), flush=True)
    test = rows(exe, model, "holdout")
    assert not seen.intersection(r[0] for r in test)
    print("holdout threshold-only", metrics(test, BASE, threshold))
    print("holdout refit", metrics(test, w, margin))


if __name__ == "__main__":
    main(*sys.argv[1:])
