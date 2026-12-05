"""Offline-only comparison of pinned Mozc Windows trace with a local scorer.

Input is the synthetic benchmark job text, never a user's IME history.
"""
import collections
import re
import statistics
import subprocess

import argparse

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("trace")
parser.add_argument("scorer")
parser.add_argument("model")
pool = parser.add_mutually_exclusive_group()
pool.add_argument("--borrow-conversion", action="store_true",
                    help="Evaluate exact-reading conversion candidates as a separate suggestion experiment")
pool.add_argument("--borrow-exact", action="store_true",
                  help="Evaluate the bounded dictionary exact-reading donor")
args = parser.parse_args()
trace, scorer, model = args.trace, args.scorer, args.model
expected = {}
candidate_lists = collections.defaultdict(dict)
exact = collections.defaultdict(dict)
exact_times = {}
for line in open(trace, encoding='utf8'):
    match = re.search(r'\bcontext_exact(_time)?\t([^\r\n]+)', line)
    if match:
        record = match[2].split('\t')
        if match[1] and len(record) == 3:
            left, reading, micros = record
            exact_times[left, reading] = int(micros)
        elif not match[1] and len(record) == 7:
            left, reading, rank, _, _, _, value = record
            exact[left, reading][int(rank)] = value
        continue
    match = re.search(r'\b(conversion|suggestion)\t([^\r\n]+)', line)
    if not match:
        continue
    record = match[2].split('\t')
    kind = match[1]
    if 'context_candidate\t' in line:
        if len(record) != 6:
            continue
        left, reading, mode, rank, cost, surface = record
        if mode == '0':
            ranks = candidate_lists[kind, left, reading]
            rank = int(rank)
            ranks[rank] = surface
    elif len(record) == 7:
        left, reading, gold, top, restored_top, restored, micros = record
        expected[kind, left, reading] = (gold, top)
if not expected or not candidate_lists:
    raise SystemExit('Missing exact-CI summary/candidate rows')
if args.borrow_exact and (not exact or not exact_times):
    raise SystemExit("Missing bounded exact-reading probe rows")
clean_input = []
pool_coverage = {}
eligible = {}
safe = re.compile(r'[ぁ-ゖァ-ヺー々一-龯]+')
for index, (key, (gold, original)) in enumerate(expected.items()):
    kind, left, reading = key
    variants = candidate_lists.get(key, {})
    vals = [variants[r] for r in sorted(variants)]
    if args.borrow_conversion and kind == 'suggestion':
        donor = candidate_lists.get(('conversion', left, reading), {})
        vals = vals + [donor[r] for r in sorted(donor)]
    if args.borrow_exact and kind == "suggestion":
        donor = exact.get((left, reading), {})
        vals += [donor[r] for r in sorted(donor)]
    vals = list(dict.fromkeys(vals))
    safe_vals = [v for v in vals if safe.fullmatch(v)]
    pool_coverage[key] = any(v in gold.split("|") for v in safe_vals)
    if not (original in safe_vals and len(safe_vals) >= 2 and safe.fullmatch(left)):
        continue
    usable = [original, *(v for v in safe_vals if v != original)]
    eligible[str(index)] = key, usable
    for mode, ctx in [('none',''), ('left',left)]:
        clean_input.append('\t'.join((str(index)+':'+mode,ctx,reading,*usable)))
if not eligible:
    raise SystemExit('No usable Windows candidate groups')
p = subprocess.run([scorer,model], text=True, check=True,
                   input='\n'.join(clean_input)+'\n', capture_output=True)
scores = collections.defaultdict(dict)
latency = []
for row in p.stdout.splitlines():
    tag, i, ok, raw, avg, ms = row.split('\t')
    if ok != '1':
        continue
    if i == '0' and tag.endswith(':left'):
        latency.append(float(ms))
    scores[tag][int(i)] = float(raw), float(avg)
def conservative(left, noctx, count):
    # Predetermined gate: prefer no override unless both normalizations agree;
    # the winner must gain relative likelihood from left context.
    if len(left) != count or len(noctx) != count:
        return 0
    best = max(left, key=lambda i:left[i][0])
    if best == 0 or best != max(left,key=lambda i:left[i][1]):
        return 0
    second = max(left[i][0] for i in left if i != best)
    if left[best][0] - second < 1.0:  # at least e:1 versus the next candidate
        return 0
    if (left[best][0]-left[0][0])-(noctx[best][0]-noctx[0][0]) < 1.0:
        return 0
    return best
outputs={}
for index, (key, variants) in eligible.items():
    noctx=scores[index+':none']; left=scores[index+':left']
    if len(noctx)!=len(variants) or len(left)!=len(variants):
        continue
    a=max(noctx,key=lambda i:noctx[i][0])
    b=max(left,key=lambda i:left[i][0])
    c=conservative(left,noctx,len(variants))
    outputs[key] = tuple(variants[i] for i in (a,b,c))
for kind in ('conversion','suggestion'):
    total = baseline = coverage = edited = 0
    wins = losses = 0
    correct = [0,0,0]
    for key,(gold,original) in expected.items():
        if key[0]!=kind: continue
        total+=1
        accepted = set(gold.split("|"))
        baseline += original in accepted
        coverage += any(x in accepted for x in candidate_lists.get(key, {}).values())
        alt=outputs.get(key, (original,)*3)
        edited += alt[2]!=original
        wins += alt[2] in accepted and original not in accepted
        losses += alt[2] not in accepted and original in accepted
        for j,v in enumerate(alt): correct[j]+=v in accepted
        print(*key,gold,original,*alt,sep='\t')
    print(kind, 'top1 baseline/model-noctx/model-left/guarded:',
          baseline,*correct,'of',total,'gold coverage first 12',coverage,'Japanese-only pool coverage',sum(v for k,v in pool_coverage.items() if k[0]==kind),
          'guarded changes',edited, 'wins',wins, 'losses',losses)
print('Warm model scorer latency (ms), synthetic replay:',
      statistics.median(latency) if latency else 'not collected')

if args.borrow_exact:
    print("Windows bounded exact dictionary lookup micros, median/max:",
          statistics.median(exact_times.values()), max(exact_times.values()))
