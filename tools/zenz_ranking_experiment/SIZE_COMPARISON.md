# Same-candidate A/B: Zenzai v3.2 xsmall vs small

The 48 previous held-out Windows conversion requests were replayed offline on the same
Linux CPU with the same pinned reference scorer and candidate lists. Stock
Mozc won 23/48, and both models used the same Q5_K_M quantization family.

| Model | Model bytes | Existing Zenzai guard | Learned ranking head | Two-pass scorer median / p95 (ms) | Context pass only median / p95 (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| xsmall | 20,970,304 | 34/48 | 37/48 | 38.9 / 60.3 | 20.8 / 34.8 |
| small | 73,871,936 | 40/48 | 45/48 | 151.0 / 226.5 | 79.1 / 117.9 |

Swapping xsmall for small yielded 6 wins/0 losses under the original fixed
guard and 8 wins/0 losses under the unchanged learned ranking head, compared
with xsmall—not a guarantee against regressions relative to plain Mozc or on
new data. Small corrected the separate split-reading regression
ファイルに＋かくが → 書くが under both rules. No coefficients or thresholds were fitted
on these 48 examples for the A/B. Three paired runs, switching run order;
the first model invocation was excluded from latency summaries.

- [Pinned xsmall](https://huggingface.co/Miwa-Keita/zenz-v3.2-xsmall-gguf/tree/42cab8392a3727d1cf80932cf2275b7d523fbb9f): SHA-256
  `00c64b3d318045a708d0cad5434faccab10f5481a49e6362864551fd0995fa58`.
- [Pinned small](https://huggingface.co/Miwa-Keita/zenz-v3.2-small-gguf/tree/ef3e66e3665fe6a19598e6578e9b88a994b647fd): SHA-256
  `29c223d4c23327b80fd13ebb5ab2555057a46317997d5da391584ffbef0db673`.
  Upstream CC BY-SA 4.0; neither model is bundled.

The context-only column estimates **a cache hit, conditional on** a completed
no-context pass while typing the exact same reading and candidate IDs/order.
It is not Windows latency and does not show that a cache hit is common.
`baseline_cache.py` is a one-entry test seam with generation invalidation,
expiry, model/reading/candidate exact matching, and protected-request bypass.
Actual candidate reuse and end-to-end key-to-candidate latency still need
Windows validation. Use xsmall or unchanged Mozc on a miss or deadline;
do not synchronously wait for an uncached small run. Ordinary typing never
waits, and date conversion bypasses caching and reranking in any live
integration. No product behavior changed.

```
python -m unittest -q
python compare_sizes.py SCORER XSMALL_GGUF SMALL_GGUF HOLDOUT24_TRACE FRESH24_TRACE --replay-reported ORIGINAL10_TRACE
```

### Prediction reuse sanity check

Across the prior 24 Windows traces, none of the 24 captured ordered
exact-reading prediction candidate lists matched its conversion list by
surface, even before checking candidate identifiers. Do not assume the
ordinary prediction list can warm this whole-list cache. A real trial would
need idle explicit-candidate precomputation or independently validated
per-candidate reuse, and must measure hit rates before enabling Small.
