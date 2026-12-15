"""Synthetic V2 replay, not an IME or an end-to-end timeout measurement.

Run: python compare_live_rank.py OLD_DLL NEW_DLL MODEL
Each row gives left, reading, expected surface, released shortlist and
optional extra selected by BuildLiveContextAiConversion (tested in C++).
The last ten contexts are separate from the development replay.
"""
import ctypes as c
from pathlib import Path
from statistics import median, quantiles
import sys
from time import perf_counter_ns, sleep

CASES = (
    ("家を", "たてる", "建てる", ("立てる", "建てる", "たてる"), "点てる"),
    ("ファイルに", "かくが", "書くが", ("核が", "角が", "各が"), "書くが"),
    ("ブレーキが", "きく", "効く", ("聞く", "聴く", "効く"), None),
    ("空き地に図書館が", "たつ", "建つ", ("立つ", "経つ", "たつ"), "建つ"),
    ("発車して二時間が", "たつ", "経つ", ("立つ", "経つ", "たつ"), "建つ"),
    ("勝負がつかないまま夜が", "あける", "明ける", ("開ける", "あける", "空ける"), "明ける"),
    ("片手で重い扉を", "あける", "開ける", ("開ける", "あける", "空ける"), "明ける"),
    ("密閉容器で梅を塩に", "つける", "漬ける", ("つける", "付ける", "着ける"), "漬ける"),
    ("バッジを制服に", "つける", "付ける", ("つける", "付ける", "着ける"), "漬ける"),
    ("霧雨の中で日傘を", "さす", "差す", ("指す", "刺す", "さす"), "差す"),
    ("地球儀の北極を指で", "さす", "指す", ("指す", "刺す", "さす"), "差す"),
    ("鉛筆で下絵を", "かく", "描く", ("書く", "各", "描く"), None),
    ("招待状の宛名を", "かく", "書く", ("書く", "各", "描く"), None),
)


def scorer(path):
    rank = c.CDLL(str(Path(path).resolve())).MozcDateRankContextV2
    rank.argtypes = (c.c_char_p, c.c_char_p, c.c_char_p,
                     c.POINTER(c.c_char_p), c.c_uint)
    rank.restype = c.c_uint
    return rank


def compare(old, new, model):
    ranks = (scorer(old), scorer(new))
    model = str(Path(model).resolve()).encode()
    times = ([], [])
    hits = [0, 0]
    gains = losses = 0
    for run in range(3):
        for i, (left, reading, gold, head, extra) in enumerate(CASES):
            words = (head, head + ((extra,) if extra else ()))
            out = [None, None]
            for arm in ((1, 0) if (i + run) % 2 else (0, 1)):
                n = len(words[arm])
                data = (c.c_char_p * n)(*(w.encode() for w in words[arm]))
                args = (model, left.encode(), reading.encode(), data, n)
                t = perf_counter_ns()
                index = ranks[arm](*args)
                ms = (perf_counter_ns() - t) / 1e6
                if index >= n:
                    raise RuntimeError(f"scorer failed: arm={arm}, case={i}")
                out[arm] = words[arm][index]
                if i == 0 and run != 1:
                    print("cold" if run == 0 else "idle10s", arm, round(ms, 2))
                else:
                    times[arm].append(ms)
            if run == 0:
                print(i, gold, *out)
                if i >= 3:
                    for arm in range(2):
                        hits[arm] += out[arm] == gold
                    gains += out[0] != gold and out[1] == gold
                    losses += out[0] == gold and out[1] != gold
        if run == 1:
            sleep(10)
    print("new-context hits / 10:", hits, "gains", gains, "losses", losses)
    for arm, ms in enumerate(times):
        p95 = quantiles(ms, n=20, method="inclusive")[18]
        print(f"arm={arm} median={median(ms):.1f} p95={p95:.1f} ms "
              f"over150={sum(t > 150 for t in ms)}/{len(ms)}")


if __name__ == "__main__":
    compare(*sys.argv[1:])
