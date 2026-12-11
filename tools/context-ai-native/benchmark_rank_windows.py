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
extra_cases = """
0	梯子を使って屋根に	のぼる	登る	上る	昇る	のぼる	昇	登	🧗	山	陽	晃
1	山頂を目指して山に	のぼる	登る	上る	昇る	のぼる	昇	登	🧗	山	陽	晃
2	採決の前に委員会に	はかる	図る	測る	はかる	計る	量る	諮る	謀る	衡	計	称る	詢る	料る
3	定規で長さを	はかる	図る	測る	はかる	計る	量る	諮る	謀る	衡	計	称る	詢る	料る
4	写真をアルバムに	はる	春	貼る	張る	はる	ハル	晴	治	🀦
5	新しいテントを	はる	春	貼る	張る	はる	ハル	晴	治	🀦
6	窓から月が	みえる	見える	みえる	視える	観える	ミエル
7	資料の表と裏を	みる	見る	みる	観る	ミル	診る	視る	看る	見	海松	觀る	水松
8	宛先を確認して荷物を	おくる	送る	贈る	おくる	おクル	御クル	お佝僂	雄クル	御佝僂	雄佝僂	オクル
9	家族と穏やかな日々を	おくる	送る	贈る	おくる	おクル	御クル	お佝僂	雄クル	御佝僂	雄佝僂	オクル
10	地図を見ながら道を	たずねる	尋ねる	訪ねる	たずねる	訊ねる	温ねる	タズネル
11	母校を久しぶりに	たずねる	尋ねる	訪ねる	たずねる	訊ねる	温ねる	タズネル
12	価格を値下げして千円に	さげる	下げる	さげる	提げる	ｓａｇｅる	sageる	サゲル
13	鞄を肩から	さげる	下げる	さげる	提げる	ｓａｇｅる	sageる	サゲル
14	工事を進めるために人を	あつめる	集める	あつめる	蒐める	鍾める	輯める	纂める	鳩める	アツメル
15	暖房をつけて部屋を	あたためる	温める	暖める	あたためる	アタタメル
16	電子レンジで弁当を	あたためる	温める	暖める	あたためる	アタタメル
17	寒いのでコートを	きる	切る	着る	きる	斬る	伐る	✂️	吉	剪る	斫る	揃る
18	紙をはさみで	きる	切る	着る	きる	斬る	伐る	✂️	吉	剪る	斫る	揃る
19	発表で具体例を	あげる	上げる	あげる	挙げる	揚げる	ａｇｅる	ageる	挙る	擧げる	称げる
20	合格した友達を	いわう	祝う	いわう	斎う	云わう	岩う	異ワウ	謂わう	イワウ
21	連絡ありがとう。明日また	あう	合う	会う	あう	遭う	逢う	遇う	會う	アウ
22	担当者: 	やまだ	山田	ヤマダ	山だ	やまだ	ヤマだ	止まだ	耶麻だ
23	2026/12/05 	どようび	土曜日	ド曜日	ど曜日	2026/12/05	2026-12-05	2026年12月5日	令和8年12月5日	2026/12/12	2026-12-12	2026年12月12日	令和8年12月12日	2026/11/28
24	ファイルに	かく	書く	各	描く	核	かく	角	格	殻	カク
25	ファイルに	かくが	核が	角が	各が	格が	殻が	かくが	カクが	書くが	画が	描くが
26	ノートに	かく	書く	各	描く	核	かく	角	格	殻	カク
27	絵を	かく	書く	各	描く	核	かく	角	格	殻	カク
28	背中を	かく	書く	各	描く	核	かく	角	格	殻	カク
29	マグロを	かいたい	解体	買いたい	飼いたい	懐胎	かいたい	拐帯	改代	海対	回帯	回体	会対	交いたい
30	猫を	かいたい	解体	買いたい	飼いたい	懐胎	かいたい	拐帯	改代	海対	回帯	回体	会対	交いたい
31	ドルを円に	かえる	変える	帰る	買える	カエル	かえる	替える	🐸	還る	蛙	代える	換える	返る
32	家に	かえる	変える	帰る	買える	カエル	かえる	替える	🐸	還る	蛙	代える	換える	返る
33	電池を	かえる	変える	帰る	買える	カエル	かえる	替える	🐸	還る	蛙	代える	換える	返る
34	水槽に濁りがある。まず水を	すくう	救う	すくう	巣食う	掬う	巣くう	済う	す空	丞う	空くう	匡う
35	海で溺れている人がいた。まず人を	すくう	救う	すくう	巣食う	掬う	巣くう	済う	す空	丞う	空くう	匡う
36	書類の角が飛び出している。端を	おる	おる	折る	織る	居る	処る	處る	御る	雄る	オル
37	布の模様を決めた。まず布を	おる	おる	折る	織る	居る	処る	處る	御る	雄る	オル
38	看板は壁に固定した。反対側にも	たてる	立てる	建てる	たてる	点てる	勃てる	断てる	絶てる	起てる	閉てる	経てる	裁てる
39	庭に新しい物置が要る。反対側にも	たてる	立てる	建てる	たてる	点てる	勃てる	断てる	絶てる	起てる	閉てる	経てる	裁てる
40	市に支払う税金がある。今月中に	おさめる	収める	納める	治める	おさめる	修める	收める	蔵める	摂める	オサメル	統める	脩める	乂める
41	十分に稽古を積んだ。茶道の奥義を	おさめる	収める	納める	治める	おさめる	修める	收める	蔵める	摂める	オサメル	統める	脩める	乂める
42	提出日が迫っている。締切を	のばす	伸ばす	延ばす	のばす	伸す	延す	抻す	ノバス
43	宿題の最後は難問だった。見直せば問題が	とける	溶ける	解ける	とける	融ける	熔ける	説ける	鎔ける	釈ける
""".strip("\n")
for line in extra_cases.splitlines():
    _, prefix, reading, *words = line.split("\t")
    CASES += ((prefix, reading, tuple(words)),)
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
order = list(range(len(CASES))) * 3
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
