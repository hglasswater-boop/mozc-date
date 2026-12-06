"""Score frozen previous-sentence fixtures on identical Windows candidates."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
from unittest.mock import patch

import ranker
from compare_sizes import compare

def lexical_context(context):
    # Evaluation only: preserve the sentence boundary when present.
    left, separator, right = context.partition("。")
    assert separator and left and right
    return right

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("runner")
    p.add_argument("xsmall")
    p.add_argument("small")
    p.add_argument("trace")
    p.add_argument("fixture")
    a = p.parse_args()
    source = {(ex[0], ex[1]): ex for ex in ranker.windows(a.trace)}
    frozen = [tuple(line.split("\t")) for line in Path(a.fixture).read_text(encoding="utf-8").splitlines()]
    assert len(frozen) == len({row[:2] for row in frozen}) == 24
    examples = [source[left, reading] for left, reading, _ in frozen]
    assert all(frozenset(gold.split("|")) == ex[2] for (_, _, gold), ex in zip(frozen, examples))
    assert set(ex[1] for ex in examples).isdisjoint(ex[1] for ex in ranker.teacher("teacher-train.tsv"))
    coefficients = json.loads(Path("calibration.json").read_text())["coefficients"]
    # Permit this one synthetic delimiter when replaying left context. The
    # existing raw replay still enforces fixed lines/tabs and exact readings.
    # Do not change the shipped runtime or train on these fixtures.
    with patch.object(ranker, "SAFE", re.compile(r"[ぁ-ゖァ-ヺー々一-龯。]+")):
        xsmall, _ = compare(examples, a.runner, a.xsmall, coefficients)
        small, t = compare(examples, a.runner, a.small, coefficients)
        # Multiple fixtures can share the shortened context. Compare one at a
        # time only if candidate pools differ; otherwise one inference is enough.
        partial = [(lexical_context(left), key, gold, words) for left,key,gold,words in examples]
        assert all(len({ex[3] for ex in partial if ex[:2]==subject[:2]}) == 1 for subject in partial)
        short, _ = compare(partial, a.runner, a.small, coefficients)

    totals = Counter()
    for left, key, gold, words in examples:
        x, s, p = xsmall[left,key],small[left,key],short[lexical_context(left),key]
        answers = (s["mozc"],x["learned"],s["guard"],s["learned"],p["learned"])
        passed = tuple(ans in gold for ans in answers)
        for label, hit in zip(("mozc","xsmall","small_guard","small","small_no_previous"),passed):
            totals[label] += hit
        totals["coverage"] += any(w in gold for w in words)
        for label, prev in (("vs_mozc",passed[0]),("previous_sentence",passed[4])):
            if prev != passed[3]:
                totals[label+("_wins" if passed[3] else "_losses")] += 1
        print(left,key,"|".join(sorted(gold)),*answers,sep="\t")
    print(json.dumps(dict(totals),sort_keys=True))
    print(f"Scored {len(t)} requests with the Small model")

if __name__ == "__main__":
    main()

