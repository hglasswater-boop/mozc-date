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
