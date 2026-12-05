"""A/B using committed synthetic Windows candidate fixtures and local model."""
import argparse
from collections import defaultdict
import math
import re
import statistics
import subprocess
import time

from async_rerank_probe import Candidate, JAPANESE, Probe

def trace(path):
    groups = defaultdict(dict)
    truth = {}
    for line in open(path, encoding="utf-8"):
        m = re.search(r"\b(conversion|suggestion)\t([^\r\n]+)", line)
        if not m:
            continue
        kind = m[1]
        fields = m[2].split("\t")
        if "context_candidate\t" in line and len(fields) == 6:
            left, reading, mode, rank, _, value = fields
            if mode == "0":
                groups[kind, left, reading][int(rank)] = value
        elif len(fields) == 7:
            left, reading, gold, top, _, _, _ = fields
            truth[kind, left, reading] = gold.split("|"), top
    for key, (gold, top) in truth.items():
        values = groups[key]
        pool = tuple(Candidate(v, i) for i, v in enumerate(dict.fromkeys(
            [top] + [values[r] for r in sorted(values) if JAPANESE.fullmatch(values[r])]
        )))
        yield *key, gold, pool

class LocalProcess:
    def __init__(self, runner, model):
        self.p = subprocess.Popen([runner, model], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                  text=True, encoding="utf-8")
    def score(self, left, reading, values):
        result = []
        for tag, prefix in (("left", left), ("none", "")):
            self.p.stdin.write("\t".join((tag, prefix, reading, *values)) + "\n")
            self.p.stdin.flush()
            rows = []
            for i in range(len(values)):
                id_, rank, ok, raw, avg, _ = self.p.stdout.readline().rstrip().split("\t")
                if (id_, int(rank), ok) != (tag, i, "1"):
                    raise ValueError("unexpected local scorer output")
                rows.append((float(raw), float(avg)))
            result.append(rows)
        return result

    def close(self):
        self.p.terminate()
        self.p.wait(timeout=2)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("trace")
    p.add_argument("scorer")
    p.add_argument("model")
    a = p.parse_args()
    scorer = LocalProcess(a.scorer, a.model)
    # Prewarm separately: not an input-path expense.
    scorer.score("コートを", "きる", ["切る", "着る"])
    done = []
    fallback = []
    stats = defaultdict(lambda: [0, 0, 0])
    def work(*args):
        t = time.monotonic()
        result = scorer.score(*args)
        done.append((time.monotonic() - t) * 1000)
        return result
    probe = Probe(work, enabled=True)
    try:
        for kind, left, key, gold, pool in trace(a.trace):
            tic = time.perf_counter()
            serial, original = probe.update(left, key, pool)
            fallback.append((time.perf_counter() - tic) * 1000)
            until = time.monotonic() + .140
            cur = original
            while time.monotonic() < until:
                cur = probe.result(serial)
                if cur != original:
                    break
                time.sleep(.001)
            total = stats[kind]
            total[0] += bool(original and original[0].value in gold)
            total[1] += bool(cur and cur[0].value in gold)
            total[2] += 1
        for kind, (orig, trial, n) in stats.items():
            print(kind, f"{orig}->{trial}/{n}")
        for label, values in (("immediate fallback", fallback), ("worker", done)):
            ordered = sorted(values)
            print(label, len(ordered), "median/p95 ms", statistics.median(ordered),
                  ordered[math.ceil(.95 * len(ordered)) - 1])
    finally:
        probe.close()
        scorer.close()

if __name__ == "__main__":
    main()
