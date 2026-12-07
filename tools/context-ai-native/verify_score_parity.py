"""Compare identical held candidate pools using the old/new scorer on Windows."""
from collections import defaultdict
from math import isfinite
from pathlib import Path
from statistics import median
import subprocess
import sys

exe = str(Path(sys.argv[1]).resolve())
model = str(Path(sys.argv[2]).resolve())
trace = Path(sys.argv[3]).read_text(encoding="utf-8", errors="replace")
entries = {}
for line in trace.splitlines():
    if line.startswith("CONTEXT_AI_V2\t"):
        _, case, expected, original, segments, *request = line.split("\t")
        if request:
            prefix, left, reading, *words = request
            entries[case] = (expected, original, prefix, left, reading, words)
assert "house" in entries and len(entries) >= 6 and "date" not in entries

# Compare full candidate lists first and a fixed three-candidate budget as a
# separate trial. The actual engine limit stays unchanged.
requests = {}
for cap in (12, 3):
    for rep in range(4):
        for case, (_, _, _, left, reading, words) in entries.items():
            requests[f"{cap}:{rep}:{case}"] = [left, reading, *words[:cap]]
body = ("\n".join("\t".join([name, *q]) for name, q in requests.items()) + "\n").encode()

def run(option):
    raw = subprocess.run([exe, model, option], input=body, stdout=subprocess.PIPE,
                         check=True, timeout=180).stdout.decode("utf-8")
    result, scores = {}, {}
    for row in raw.splitlines():
        kind, name, *rest = row.split("\t")
        if kind == "result":
            assert name not in result
            result[name] = int(rest[0]), float(rest[1])
        else:
            index, *vals = rest
            key = (name, int(index))
            assert kind == "score" and key not in scores
            scores[key] = tuple(map(float, vals))
    assert result.keys() == requests.keys()
    assert len(scores) == sum(len(q) - 2 for q in requests.values())
    return result, scores

ref, ref_scores = run("--bench-reference")
new, new_scores = run("--bench")
batch, batch_scores = run("--bench-batch")
assert ref_scores.keys() == new_scores.keys() == batch_scores.keys()
assert all(isfinite(v) for table in (ref_scores, new_scores, batch_scores)
           for vec in table.values() for v in vec)
delta = max(abs(a - b) for key, val in ref_scores.items()
            for a, b in zip(val, new_scores[key]))
assert delta <= 0.002, delta
assert all(ref[name][0] == new[name][0] for name in requests)
print(f"SHARED_PARITY scores={len(ref_scores)} ranks={len(requests)} max_abs={delta:.6f}")
batch_rank_changes = sum(ref[name][0] != batch[name][0] for name in requests)
batch_delta = max(abs(a - b) for key, val in ref_scores.items()
                  for a, b in zip(val, batch_scores[key]))
print(f"BATCH_EXPERIMENT rank_changes={batch_rank_changes}/{len(requests)} max_abs={batch_delta:.6f}")
for cap in (12, 3):
    timings = defaultdict(list)
    for mode, records in (("old", ref), ("shared", new), ("batch_experimental", batch)):
        hits = 0
        house = []
        for case, (expected, original, prefix, _, _, words) in entries.items():
            for rep in (1, 2, 3):
                index, elapsed = records[f"{cap}:{rep}:{case}"]
                timings[mode].append(elapsed)
                observed = prefix + words[index] if elapsed <= 150 else original
                hits += observed == expected
                if case == "house":
                    house.append((round(elapsed, 1), observed))
        seq = timings[mode]
        print(f"SHARED_BENCH cap={cap} mode={mode} median_ms={median(seq):.1f} "
              f"within150={sum(x <= 150 for x in seq)}/{len(seq)} "
              f"correct150={hits}/{len(seq)} house={house}")
