"""Reference consumer for reviewing snapshots. Not linked into Mozc."""
from datetime import date, timedelta
from types import MappingProxyType
from collections import defaultdict
import json

from trend_preview import HIRA, JAPANESE, MAX_ROWS, QID, SURFACE, reading

MAX_SNAPSHOT_BYTES = 48 * 1024

def read_snapshot(path, today):
    with open(path, "rb") as handle:
        data = handle.read(MAX_SNAPSHOT_BYTES + 1)
    if len(data) > MAX_SNAPSHOT_BYTES:
        raise ValueError("oversized snapshot")
    stored = json.loads(data)
    if stored.get("format") != 1 or stored.get("state") != "preview-only":
        raise ValueError("unknown snapshot")
    since = date.fromisoformat(stored["as_of"])
    expiry = date.fromisoformat(stored["expires_on"])
    if expiry != since + timedelta(days=21) or not since <= today < expiry:
        raise ValueError("old, future, or malformed snapshot")
    entries = stored["entries"]
    if not isinstance(entries, list) or not entries or len(entries) > MAX_ROWS:
        raise ValueError("invalid entry count")
    grouped = defaultdict(list)
    seen = set()
    for row in entries:
        key, word, qid = row["reading"], row["word"], row["wikidata"]
        if not (HIRA.fullmatch(key) and SURFACE.fullmatch(word) and
                JAPANESE.search(word) and reading(word) is None and QID.fullmatch(qid)):
            raise ValueError("invalid entry")
        if (key, word) not in seen:
            grouped[key].append(word)
            seen.add((key, word))
    return expiry, MappingProxyType({k: tuple(v) for k, v in grouped.items()})

class OverlayPreview:
    def __init__(self):
        self._snapshot = None

    def refresh(self, candidate_path, today):
        # A failed refresh keeps the previous valid snapshot.
        try:
            candidate = read_snapshot(candidate_path, today)
            if self._snapshot and candidate[0] < self._snapshot[0]:
                return False
        except (OSError, ValueError, TypeError, KeyError, AttributeError):
            return False
        self._snapshot = candidate
        return True

    def append(self, key, existing, today, *, protected, limit=2):
        # Production must determine protected from built-in date/other
        # candidate provenance, not this helper or a list of words.
        base = tuple(existing)
        active = self._snapshot
        if protected or active is None or today >= active[0]:
            return base
        extra = [word for word in active[1].get(key, ()) if word not in base]
        return base + tuple(extra[:min(max(limit, 0), 2)])
