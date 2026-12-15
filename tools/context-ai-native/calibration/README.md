# Offline calibration experiment (not deployed)

Base: paired + distinct-initial scorer 53b2854. This directory is a
standalone experiment. No IME code, protected candidate checks, deadline,
or distributed model weights are modified. There are no live input hooks.
Use only the synthetic fixtures checked in here.

## Frozen protocol

* `train.tsv`: 39 prior synthetic teaching rows, 20 readings.
* `dev.tsv`: 81 prior synthetic contexts with fixed, deduplicated candidate
  lists derived from Windows conversion traces. These are offline shortlists,
  not a fresh observation of TSF or end-to-end conversion.
* `holdout.tsv`: 60 newly authored contexts with manually specified lists
  (26 readings). No reading occurs in either of the preceding splits. Frozen
  LF/UTF-8 SHA-256 `b89606326386e143fb4de96135a89437d93aacea2f3f3cd3f1d033021c6e5f86`.
  Never use this set for further tuning.
* Columns are left, reading, accepted spellings separated by |, then ordered
  candidate surfaces. No text-specific features or generation.
* Capture the native paired scores once per fixture. Check the reference
  decision against the actual C++ policy. Compare the shipped margin 0.30
  with 0.15/0.45/0.60, and refit all seven relative score, rank and surface
  coefficients using L2 strengths 0.04/0.12/0.36. Keep the positive
  contextual-gain guard. Preselect a threshold-only and a refitted challenger
  using **dev** loss count first and hits second (first grid entry breaks
  ties). No holdout rows are scored until both choices are fixed.

## Result

| Variant | Development | Held out | Held-out wins / losses vs reference |
| --- | ---: | ---: | ---: |
| Original coefficients and 0.30 | 73/81 | 58/60 | reference |
| Margin only: 0.45 | 74/81 | 56/60 | 0 / 2 |
| Refit: L2 0.04, margin 0.45 | 74/81 | 57/60 | 0 / 1 |

Neither change is suitable for deployment. Both lose 子供に絵本を｜すすめる;
the threshold-only version also loses 寒さに強い常緑樹の｜まつ.
Seven of the eight original development errors have **no** accepted
candidate in the shortlist. Reweighting cannot recover those. Full model
fine-tuning is not warranted by this small sample. The GGUF has not
been trained, modified, or redistributed. These are not general Japanese
accuracy rates or Windows timing results.

## Reproduction

Python 3.10+, a C++17 compiler, and a build of the pinned azooKey/llama.cpp
at 88b97a47dc7f5892e2d5a6856fbe9cfe237f9e5c are required. From this
directory on Linux, set LLAMA to that checkout, LIB to its library directory
and MODEL to the verified Small Q5_K_M GGUF from ../NOTICES.txt:

```sh
c++ -std=c++17 -O3 -I.. -I"$LLAMA/include" -I"$LLAMA/ggml/include" \
  capture.cpp ../zenz/runner.cpp -L"$LIB" -Wl,-rpath,"$LIB" -lllama -pthread -o capture
python3 compare.py ./capture "$MODEL"
```

Output tuples: reference hits, challenger hits, gains, regressions,
candidate coverage, number of cases. Near-tie scores may vary by backend.
