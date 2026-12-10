"""Compare exact native DLL ranks and warm full-inference time (synthetic inputs only)."""
import ctypes
from pathlib import Path
from random import Random
from statistics import median, quantiles
from sys import argv
from time import perf_counter

CASES = (
    ("庭に新しい物置が要る。反対側にも", "たてる", ("立てる", "建てる", "たてる")),
    ("校庭で旗を", "たてる", ("立てる", "建てる", "たてる")),
    ("旅行の計画を", "たてる", ("立てる", "建てる", "たてる")),
    ("ファイルに", "かくが", ("各が", "書くが", "描くが")),
    ("壁に絵を", "かく", ("書く", "描く", "掻く")),
    ("かゆい背中を", "かく", ("書く", "掻く", "描く")),
    ("電池を", "かえる", ("変える", "換える", "替える")),
    ("玄関から家に", "かえる", ("変える", "帰る", "返る")),
    ("梯子を使って屋根に", "のぼる", ("登る", "上る", "のぼる")),
    ("定規で長さを", "はかる", ("図る", "測る", "計る")),
    ("冬にコートを", "きる", ("切る", "着る", "きる")),
    ("新しいテントを", "はる", ("貼る", "張る")),
    ("猫を", "かいたい", ("解体", "飼いたい", "買いたい")),
    ("実家は、駅のすぐ近くです。", "えき", ("駅", "液", "益")),
)
old_dll, new_dll, model = (Path(x).resolve() for x in argv[1:])
model_arg = str(model).encode("utf-8")
runner = []
for path in (old_dll, new_dll):
    rank = ctypes.CDLL(str(path)).MozcDateRankContextV2
    rank.argtypes = (ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p,
                     ctypes.POINTER(ctypes.c_char_p), ctypes.c_uint)
    rank.restype = ctypes.c_uint
    runner.append(rank)


def score(rank, case):
    args = (*(v.encode("utf-8") for v in case[:2]),
            (ctypes.c_char_p * len(case[2]))(*(v.encode("utf-8") for v in case[2])),
            len(case[2]))
    started = perf_counter()
    winner = rank(model_arg, *args)
    elapsed = (perf_counter() - started) * 1000
    assert winner < len(case[2]), (case, winner)
    return winner, elapsed


cold = [score(rank, CASES[0])[1] for rank in runner]
print("Cold first call (initialization + inference):", cold, flush=True)
order = list(range(len(CASES))) * 5
Random(29).shuffle(order)
times = ([], [])
for j, case_idx in enumerate(order):
    scores = [None, None]
    for i in ((0, 1) if j % 2 == 0 else (1, 0)):
        scores[i], t = score(runner[i], CASES[case_idx])
        times[i].append(t)
    assert scores[0] == scores[1], (case_idx, scores)

print(f"Exact ranking parity: {len(order)}/{len(order)} calls")
for name, ms in zip(("baseline", "trial"), times):
    p95 = quantiles(ms, n=20, method="inclusive")[18]
    counts = [sum(t <= deadline for t in ms) for deadline in (150, 200, 250)]
    print(f"{name}: median={median(ms):.1f} ms; p95={p95:.1f} ms; "
          f"150/200/250ms hits={counts}/{len(ms)}")
