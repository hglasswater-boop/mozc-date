"""Train a tiny local selector on labeled synthetic kana conversion examples."""
from collections import defaultdict
import argparse, json, math, re, subprocess
from pathlib import Path

SAFE = re.compile(r"[ぁ-ゖァ-ヺー々一-龯]+")
FEATURES = ("left_raw", "left_avg", "gain_raw", "gain_avg", "original_rank",
            "surface_length", "same_as_reading")
# Fixed before scoring test data. No thresholds fitted on test data.
PROMOTION_MARGIN = 0.30
REGULARIZATION = 0.12

def teacher(path):
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        left, reading, answer, *words = line.split("\t")
        yield left, reading, frozenset(answer.split("|")), tuple(dict.fromkeys(words))

def windows(path):
    groups = defaultdict(dict)
    for row in Path(path).read_text(encoding="utf-8").splitlines():
        if "context_candidate\tconversion\t" in row:
            _, _, left, reading, mode, rank, _, word = row.split("\t",7)
            if mode == "0":
                groups[left, reading][int(rank)] = word
        elif re.search(r"\bconversion\t", row) and not "context_candidate" in row:
            _, left, reading, gold, base, _, _, _ = row.split("\t")
            groups[left, reading][0] = base
            groups[left, reading][-1] = gold
    for (left, reading), ranks in groups.items():
        if -1 in ranks:
            yield (left, reading, frozenset(ranks[-1].split("|")),
                   tuple(dict.fromkeys(ranks[i] for i in sorted(ranks) if i >= 0)))

def rescore(exs, runner, model):
    messages, allowed = [], {}
    for i,(left, reading, gold, words) in enumerate(exs):
        if words and SAFE.fullmatch(left) and SAFE.fullmatch(reading) and SAFE.fullmatch(words[0]):
            indexed = [(rank, w) for rank,w in enumerate(words) if SAFE.fullmatch(w)]
            if len(indexed) > 1:
                allowed[i] = indexed
                for mode, context in (("a",left),("b","")):
                    messages.append("\t".join((f"{i}:{mode}", context, reading, *(w for _,w in indexed))))
    p=subprocess.run([runner,model],input="\n".join(messages)+"\n",
                     text=True,check=True,capture_output=True)
    rows=defaultdict(dict)
    for line in p.stdout.splitlines():
        tag,j,ok,raw,avg,_=line.split("\t")
        if ok=="1":
            v=tuple(map(float,(raw,avg)))
            if all(math.isfinite(x) for x in v):
                rows[tag][int(j)]=v
    out=[]
    for i, (left, reading, gold, words) in enumerate(exs):
        indexed=allowed.get(i,[])
        a,b=rows[f"{i}:a"],rows[f"{i}:b"]
        good=bool(indexed) and len(a)==len(b)==len(indexed)
        features=[]
        if good:
            for j,(orig_rank,w) in enumerate(indexed):
                r,u=(a[j][k]-a[0][k] for k in (0,1))
                gr,gu=(a[j][k]-a[0][k]-b[j][k]+b[0][k] for k in (0,1))
                x=(r/4,u/3,gr/4,gu/3,math.log1p(orig_rank)/2,
                   (len(w)-len(words[0]))/3,float(w==reading)-float(words[0]==reading))
                features.append((w,x))
        out.append((left,reading,gold,words,features))
    return out

def dot(a,b):
    return sum(x*y for x,y in zip(a,b))

def fit(rows):
    w=[0.0]*len(FEATURES)
    training=[[(x,v in gold) for v,x in fs] for _,_,gold,_,fs in rows
              if fs and any(v in gold for v,_ in fs)]
    if not training:
        raise ValueError("no usable labeled training examples")
    for _ in range(800):
        g=[REGULARIZATION * k for k in w]
        for rs in training:
            s=[dot(w,x) for x,_ in rs]
            top=max(s)
            e=[math.exp(y-top) for y in s]
            z=sum(e)
            gold_norm=sum(y for y,(_,label) in zip(e,rs) if label)
            for (x,label),y in zip(rs,e):
                change=(y/z - (y/gold_norm if label else 0))/len(training)
                for j,v in enumerate(x):
                    g[j]+=change*v
        w=[u-.15*v for u,v in zip(w,g)]
    return w

def choices(fs,w):
    if not fs:
        return None,None
    best=max(range(len(fs)),key=lambda j:fs[j][1][0])
    a=fs[best][1]
    max_other=max((x[0] for j,(_,x) in enumerate(fs) if j!=best),default=a[0])
    if best and best==max(range(len(fs)),key=lambda j:fs[j][1][1]) and 4*(a[0]-max_other)>=1 and 4*a[2]>=1:
        stock=fs[best][0]
    else:
        stock=fs[0][0]
    scores=[dot(w,x) for _,x in fs]
    win=max(range(len(fs)),key=scores.__getitem__)
    second=max((s for j,s in enumerate(scores) if j!=win),default=scores[win])
    if win and scores[win]-second>=PROMOTION_MARGIN and fs[win][1][2]>0:
        learned=fs[win][0]
    else:
        learned=fs[0][0]
    return stock,learned

def test(name,rows,w):
    original=stock=learned=wins=loss=cov=0
    for left,reading,gold,words,fs in rows:
        base=words[0] if words else ""
        x,y=choices(fs,w)
        x=x or base
        y=y or base
        original+=base in gold
        stock+=x in gold
        learned+=y in gold
        wins+=y in gold and x not in gold
        loss+=x in gold and y not in gold
        cov+=any(v in gold for v in words)
        print(name,left,reading,base,x,y,"|".join(sorted(gold)), sep="\t")
    print(name, f"top-1 Mozc/Zenzai/Learned: {original}/{stock}/{learned} of {len(rows)}",
          f"vs Zenzai wins/losses {wins}/{loss}; coverage {cov}")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("runner")
    p.add_argument("model")
    p.add_argument("windows_trace")
    p.add_argument("--weights",type=Path,default=Path("calibration.json"))
    p.add_argument("--frozen", action="store_true", help="Test saved coefficients without fitting")
    a=p.parse_args()
    train=list(teacher("teacher-train.tsv"))
    cal=list(teacher("teacher-test.tsv"))
    win=list(windows(a.windows_trace))
    assert not {r[1] for r in train}.intersection(r[1] for r in cal+win)
    if a.frozen:
        saved=json.loads(a.weights.read_text(encoding="utf-8"))
        w=saved["coefficients"]
        if (tuple(saved["features"]) != FEATURES or saved["margin"] != PROMOTION_MARGIN
                or len(w) != len(FEATURES) or not all(math.isfinite(v) for v in w)):
            raise ValueError("invalid or incompatible saved ranker")
    else:
        w=fit(rescore(train,a.runner,a.model))
        a.weights.write_text(json.dumps({"kind":"experimental-ranking-head","features":FEATURES,
             "coefficients":w,"margin":PROMOTION_MARGIN},indent=2)+"\n",encoding="utf-8")
    test("teacher-test",rescore(cal,a.runner,a.model),w)
    test("windows-test",rescore(win,a.runner,a.model),w)
if __name__=="__main__":
    main()
