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
    group = p.add_mutually_exclusive_group()
    group.add_argument("--wait", dest="wait", action="store_true",
                       help="Wait only on explicit conversion (default)")
    group.add_argument("--no-wait", dest="wait", action="store_false",
                       help="Return standard candidates immediately")
    p.set_defaults(wait=True)
    a = p.parse_args()
    scorer = LocalProcess(a.scorer, a.model)
    # Prewarm separately: not an input-path expense.
    scorer.score("コートを", "きる", ["切る", "着る"])
    done = []
    first_ms = defaultdict(list)
    stats = defaultdict(lambda: [0, 0, 0, 0])
    def work(*args):
        t = time.monotonic()
        result = scorer.score(*args)
        done.append((time.monotonic() - t) * 1000)
        return result
    probe = Probe(work, enabled=True, wait_for_conversion=a.wait)
    try:
        for kind, left, key, gold, pool in trace(a.trace):
            tic = time.perf_counter()
            operation = probe.convert if kind == "conversion" else probe.update
            serial, first = operation(left, key, pool)
            first_ms[kind].append((time.perf_counter() - tic) * 1000)
            original = pool
            until = time.monotonic() + .140
            cur = first
            while time.monotonic() < until:
                cur = probe.result(serial)
                if cur != original:
                    break
                time.sleep(.001)
            total = stats[kind]
            total[0] += bool(original and original[0].value in gold)
            total[1] += bool(first and first[0].value in gold)
            total[2] += bool(cur and cur[0].value in gold)
            total[3] += 1
        print("Wait for explicit conversion:", a.wait)
        for kind, (orig, first, trial, n) in stats.items():
            print(kind, f"baseline/first/settled={orig}/{first}/{trial} of {n}")
        for label, values in [*((f"{kind} first response", v) for kind, v in first_ms.items()),
                              ("worker", done)]:
            if not values:
                continue
            ordered = sorted(values)
            print(label, len(ordered), "median/p95 ms", statistics.median(ordered),
                  ordered[math.ceil(.95 * len(ordered)) - 1])
    finally:
        probe.close()
        scorer.close()

if __name__ == "__main__":
    main()
