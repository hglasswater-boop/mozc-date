"""Reproducible A/B with identical candidate pools and fixed policies."""
import argparse
from collections import defaultdict
import json
import math
import statistics
from pathlib import Path
from unittest.mock import patch

import ranker

def compare(examples, runner, model, coefficients):
    durations = defaultdict(dict)
    run = ranker.subprocess.run
    def measured_run(*args, **kwargs):
        p = run(*args, **kwargs)
        for line in p.stdout.splitlines():
            tag, index, ok, _, _, ms = line.split("\t")
            if index == "0" and ok == "1":
                case, mode = tag.split(":")
                durations[int(case)][mode] = float(ms)
        return p

    with patch.object(ranker.subprocess, "run", side_effect=measured_run):
        rows = ranker.rescore(examples, runner, model)
    candidates = {}
    for left, reading, gold, words, features in rows:
        base = words[0] if words else ""
        existing, adapted = ranker.choices(features, coefficients)
        candidates[left, reading] = {"gold": gold, "mozc":base,
                                     "guard":existing or base, "learned":adapted or base}
    return candidates, durations

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("runner")
    p.add_argument("xsmall")
    p.add_argument("small")
    p.add_argument("traces", nargs="+")
    p.add_argument("--replay-reported")
    a = p.parse_args()
    coefficients = json.loads(Path("calibration.json").read_text())["coefficients"]
    examples = [ex for fn in a.traces for ex in ranker.windows(fn)]
    assert len(examples) == len({(x[0],x[1]) for x in examples})
    assert not {x[1] for x in examples}.intersection(x[1] for x in ranker.teacher("teacher-train.tsv"))
    d = defaultdict(list)
    hot = defaultdict(list)
    cached = {}
    for order in (("xsmall", "small"), ("small", "xsmall"), ("xsmall", "small")):
        for name in order:
            v, t = compare(examples, a.runner, getattr(a,name), coefficients)
            assert name not in cached or cached[name] == v
            cached[name] = v
            for i, timing in t.items():
                if i!=min(t) and set(timing)=={"a","b"}:
                    d[name].append(timing["a"]+timing["b"])
                    hot[name].append(timing["a"])
    for name, data in cached.items():
        latencies = sorted(d[name])
        print(name, len(data), *[sum(r[method] in r["gold"] for r in data.values())
                                  for method in ("mozc", "guard", "learned")],
              "two-pass ms median/p95/max", statistics.median(latencies),
              latencies[math.ceil(.95*len(latencies))-1], latencies[-1])
        cached_latency = sorted(hot[name])
        print(name, "exact-cache hit; left-context scoring only ms median/p95/max",
              statistics.median(cached_latency), cached_latency[math.ceil(.95*len(cached_latency))-1],
              cached_latency[-1], "under 100/150ms",
              sum(x<=100 for x in cached_latency),sum(x<=150 for x in cached_latency),len(cached_latency))
    for method in ("guard","learned"):
        wins=losses=0
        for k, x in cached["xsmall"].items():
            y=cached["small"][k]
            w=y[method] in y["gold"] and x[method] not in x["gold"]
            l=x[method] in x["gold"] and y[method] not in y["gold"]
            wins+=w
            losses+=l
            if w or l:
                print(method, "win" if w else "loss", *k,x[method],y[method],sep="\t")
        print(method,"wins/losses",wins,losses)
    if a.replay_reported:
        ex=[x for x in ranker.windows(a.replay_reported) if x[:2]==("ファイルに","かくが")]
        for name in ("xsmall","small"):
            v,_=compare(ex,a.runner,getattr(a,name),coefficients)
            print("reported", name, v["ファイルに","かくが"])

if __name__ == "__main__":
    main()
