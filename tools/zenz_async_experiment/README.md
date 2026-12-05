# Optional local Zenzai evaluation (synthetic fixtures only)

This compares standard Mozc candidate order against a fixture-only, disabled-by-default async reranking harness. It does not alter/install an IME or package a model. The first candidate list is returned immediately; only a result for its current generation, before the deadline and before user selection, is eligible. Refresh the generation on focus changes, text edits, selection changes or commits. This is not a TSF implementation.

1. Use the [C++ reference checkout](https://github.com/KazumaProject/kana-kanji-conversion-c-plus-plus/tree/f8af0c2e6a7538f83e7483e9171ebec04fd963a0) at the linked commit with pinned submodules. In that checkout apply `zenz-reference.patch` and copy `replay.cpp` to its root. Build the `context_replay` target (CMake Release, `ENABLE_ZENZ=ON`).
2. Supply a local copy of the [Zenzai xsmall Q5_K_M fixture model](https://huggingface.co/Miwa-Keita/zenz-v3.2-xsmall-gguf/tree/42cab8392a3727d1cf80932cf2275b7d523fbb9f), SHA-256 `00c64b3d318045a708d0cad5434faccab10f5481a49e6362864551fd0995fa58`. The upstream model terms apply. This harness does not download anything; never pass personal or editor data to the fixture runner.
3. Save only published synthetic benchmark rows (`context_candidate` and tab-separated conversion/suggestion summaries) from [Windows CI](https://github.com/hglasswater-boop/mozc-date/actions/runs/47470008554). Exclude the original first ten reading/context pairs for the independent 24-case slice. Run `python -m unittest -v` and `python compare_async.py TRACE SCORER MODEL` from this folder.

On the independent Windows trace re-ranked by Zenzai on warm Linux, conversion was 14→19/24 and suggestion stayed 14/24. Returning unchanged candidates took 0.028 ms median, 0.046 ms empirical p95 in the fixture harness (excludes Mozc and Windows TSF). The two-pass worker took 35.7 ms median, 60.4 ms p95 across 21 eligible candidate groups. The harness does not claim those times for Windows keystrokes. Candidate expansion and actual Windows integration are separate tests.

## Wait policy for explicit conversion

When the trial is enabled, explicit conversion now defaults to `--wait`: wait
up to 150 ms in this harness, then return the original list if unavailable,
invalidated, or errored. `--no-wait` returns the unmodified list immediately;
a later result is only eligible for the same generation before selection.
Typing suggestions never wait in either mode. These are experiment flags only,
not settings in the Windows IME.

| Mode | First conversion result | Settled conversion result | First result median (p95) |
| --- | --- | --- | --- |
| `--wait` (default) | 19/24 | 19/24 | 37.5 ms (54.6 ms) |
| `--no-wait` | 14/24 | 19/24 | 0.035 ms (0.057 ms) |

Same independent Windows candidate fixture; local warm Linux harness timings,
not Windows application latency. Suggestion is 14/24 in both modes.
