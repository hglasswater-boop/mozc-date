"""Replay fixed synthetic OSS-engine traces against the bundled Windows DLL."""
import ctypes
from pathlib import Path
from time import perf_counter
import sys

root = Path(sys.argv[1]).resolve()
rows = {}
for line in Path(sys.argv[2]).read_text(encoding="utf-8", errors="replace").splitlines():
    if line.startswith("CONTEXT_AI_V2\t"):
        _, case, expected, original, segments, *request = line.split("\t")
        if case in rows:
            raise RuntimeError(f"Duplicate trace: {case}")
        rows[case] = (expected, original, segments, request)

expected_rows = {
    "house", "flag", "plan", "drawing", "scratch", "brake", "house_committed",
    "file", "date",
}
if rows.keys() != expected_rows:
    raise RuntimeError(f"Unexpected trace rows: {sorted(rows)}")

model = str(root / "mozc_date_context_small.gguf").encode("utf-8")
rank = ctypes.CDLL(str(root / "mozc_date_context_ai.dll")).MozcDateRankContextV1
rank.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p,
                 ctypes.POINTER(ctypes.c_char_p), ctypes.c_uint]
rank.restype = ctypes.c_uint


def score(left, reading, candidates):
    words = (ctypes.c_char_p * len(candidates))(
        *(c.encode("utf-8") for c in candidates)
    )
    start = perf_counter()
    index = rank(model, left.encode("utf-8"), reading.encode("utf-8"),
                 words, len(words))
    return index, (perf_counter() - start) * 1000


# Measure cold model initialization separately from subsequent calls.
_, cold_ms = score("家を", "たてる", ["立てる", "建てる"])
print(f"Cold model replay: {cold_ms:.1f} ms")
after = {}
for case, (expected, original, segments, request) in rows.items():
    if not request:
        print(f"{case}: {segments} segment(s), AI skipped, native={original}")
        after[case] = original
        continue
    prefix, left, reading, *candidates = request
    index, elapsed = score(left, reading, candidates)
    assert index < len(candidates), case
    result = prefix + candidates[index]
    after[case] = result
    observed_at_deadline = result if elapsed <= 150 else original
    print(f"{case}: {segments} segment(s), native={original}, model={result}, "
          f"expected={expected}, 150ms={observed_at_deadline}, {elapsed:.1f} ms")

# Require real candidate pools, not a hard-coded synonym list, for the
# regression and contrast whose model behavior we know.
for case in ("house", "flag", "plan", "house_committed"):
    expected, original, _, request = rows[case]
    assert request, f"{case}: no eligible real converter request ({original})"
    assert after[case] == expected, (case, after[case], expected)

assert not rows["date"][3], "Protected date must not reach the model"

# Keep the conversion policy unchanged; replay each initial candidate prefix
# using both actual OSS candidate rank and elapsed end-to-end native inference.
# This is a focused diagnostic set, not an independent quality benchmark.
from statistics import median

caps = (3,) if '--release-gate' in sys.argv[3:] else (2, 3, 4, 6, 8, 12)
for cap in caps:
    native_hits = model_hits = deadline_hits = 0
    deadlines = preserved = 0
    improvements = regressions = 0
    batch = []
    house_in_budget = 0
    date_and_stock_controls_ok = True
    for case, (expected, original, _, request) in rows.items():
        if not request:
            continue
        prefix, left, reading, *all_candidates = request
        pool = all_candidates[:cap]
        samples = [score(left, reading, pool) for _ in range(3)]
        winners = {index for index, _ in samples}
        assert len(winners) == 1, (case, cap, winners)
        index = winners.pop()
        assert index < len(pool), (case, cap, index)
        result = prefix + pool[index]
        times = [elapsed for _, elapsed in samples]
        batch.extend(times)
        under = sum(elapsed <= 150 for elapsed in times)
        if case == 'house' and result == expected:
            house_in_budget = under
        if original == expected and result != expected and under:
            date_and_stock_controls_ok = False
        deadline_hits += under * (result == expected)
        deadline_hits += (len(times) - under) * (original == expected)
        native_hits += original == expected
        model_hits += result == expected
        deadlines += under
        preserved += result == after[case]
        improvements += original != expected and result == expected
        regressions += original == expected and result != expected
        expected_index = next(
            (j + 1 for j, word in enumerate(all_candidates)
             if prefix + word == expected), 0
        )
        print(f"CAP_DETAIL cap={cap} {case} size={len(pool)}/{len(all_candidates)} "
              f"expected_native_rank={expected_index} result={result} "
              f"warm_ms={','.join(f'{ms:.1f}' for ms in times)} within={under}/3")
    print(f"CAP_SUMMARY cap={cap} native_hits={native_hits} model_hits={model_hits} "
          f"deadline_hits={deadline_hits}/{len(batch)} "
          f"within150ms={deadlines}/{len(batch)} median_ms={median(batch):.1f} "
          f"preserved_full={preserved} improvements={improvements} "
          f"regressions={regressions}")

    if "--release-gate" in sys.argv[3:]:
        assert cap == 3
        assert house_in_budget >= 2, house_in_budget
        assert deadlines >= 3 * len(batch) // 4, (deadlines, len(batch))
        assert date_and_stock_controls_ok and deadline_hits > native_hits * 3
        print(f"RELEASE_SPEED_GATE passed within150={deadlines}/{len(batch)} house={house_in_budget}/3")
