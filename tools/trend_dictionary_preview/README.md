# Trend dictionary preview

Prototype only. This folder does not install, import, or edit any Mozc dictionary.
The fetcher and reader are separate from keyboard/composition processing.

- [Wikimedia Analytics](https://doc.wikimedia.org/generated-data-platform/aqs/analytics-api/reference/page-views.html) is a discovery signal: articles on Japanese Wikipedia that rose at least 20 positions compared with a week earlier. It is not a social-trends feed.
- Readings come from [Wikidata P1814](https://www.wikidata.org/wiki/Property:P1814), and word surfaces from identical Japanese labels on those same items. [Structured data is CC0](https://www.wikidata.org/wiki/Wikidata:Licensing). Skip ambiguous/qualified readings, mismatched titles, ASCII-only surfaces and kana-only forms; do not infer unknown readings. Does not collect article text.
- Network calls contain only dates and public article titles from the feed. No typing, personal dictionaries, or app context enters the fetcher. Fixed first-party HTTPS destinations only, no redirects, response and candidate caps, retry limits. Empty, failed or malformed updates leave the prior snapshot alone; the priority overlay expires the cached data after 21 days.
- The local reader demonstrates exact-reading lookup and can only append at most two previously unavailable surfaces behind standard candidates. A protected list (e.g. date results) is returned unchanged. The production caller must determine protection from actual candidate provenance and must not change IDs, reading spans, or commits.

```
python -m unittest -v
python trend_preview.py --date 2026-12-03 --output trend-preview.json
```

Next production phase: a reviewed, signed snapshot feed, an off-by-default background downloader, expiry/rollback and on-device settings, and a separate low-priority dictionary backend. Use a monotonic version and the pinned trust key for runtime downloads; the prototype preview reader does **not** establish publisher trust. Keep the core system/user dictionaries and the date rewriter intact; verify quality, false positives, date-order preservation, and Windows resume/offline behavior before integration. No automatic task or dictionary publication is enabled.
