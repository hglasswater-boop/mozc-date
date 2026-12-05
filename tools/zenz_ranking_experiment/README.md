# Local Japanese candidate-ranking experiment

This experiment learns seven coefficients on top of the existing local Zenzai
scores. It does not alter the GGUF, acquire keystrokes, install an IME, or add
candidate strings. Inputs here are entirely synthetic fixtures. The learned
head uses relative context/no-context scores, the existing rank and surface
features. The promotion rule was fixed before scoring evaluation cases.

- Training: 39 authored contexts and accepted surfaces, no exact reading shared
  with either evaluation split.
- Synthetic assessment: 16 additional contexts. The first column of scores in
  this split is the original *authored* ordering, not a real Mozc result.
- Transfer assessment: 24 previous, independent labeled Windows engine cases.
  Actual Mozc candidates are scored offline by the pinned local Zenzai runner.
- `windows-fresh-cases.tsv`: additional confirmed-input candidates to be
  captured by Windows CI; frozen before their outputs are observed. The last
  two rows are protected examples, not part of the main accuracy tally.

| Data | Original first candidate | Existing Zenzai guard | Learned head |
| --- | ---: | ---: | ---: |
| Additional authored candidates | 11/16 | 13/16 | 15/16 |
| Actual Windows candidates, offline replay | 14/24 | 19/24 | 20/24 |

The Windows net +1 versus existing Zenzai comprises two wins (暖める and 挙げる)
and one regression (道を尋ねる→訪ねる). The original reported split かくが is not
fixed by this head alone. Do not ship based on these small tests. No claim about
TSF latency or Japanese typing in an app. The default bounded wait mode and
protection of dates apply to any eventual product integration, not this proof.

Use the same model/scorer and Windows trace as the earlier
[Zenzai experiment](https://github.com/hglasswater-boop/mozc-date/tree/b6e7e5c08af6a915e9bb4d2f0cd2d403d57124bd/tools/zenz_async_experiment).
From this directory:

```
python -m unittest -v
python ranker.py SCORER GGUF WINDOWS_TRACE --frozen
```
