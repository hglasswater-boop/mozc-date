"""Experimental fixture-only reranker. Not part of the Windows IME."""
from dataclasses import dataclass
import math
import re
import threading
import time

JAPANESE = re.compile(r"[ぁ-ゖァ-ヺー々一-龯]+")


@dataclass(frozen=True)
class Candidate:
    value: str
    original_id: int


def pick(with_left, without_left):
    """Same fixed guard as evaluate_japanese_context.py."""
    if len(with_left) != len(without_left) or len(with_left) < 2:
        return 0
    if not all(math.isfinite(v) for scores in (with_left, without_left)
               for row in scores for v in row):
        return 0
    best = max(range(len(with_left)), key=lambda i: with_left[i][0])
    if best == 0 or best != max(range(len(with_left)), key=lambda i: with_left[i][1]):
        return 0
    raw = with_left[best][0]
    if raw - max(row[0] for i, row in enumerate(with_left) if i != best) < 1:
        return 0
    if raw - with_left[0][0] - (without_left[best][0] - without_left[0][0]) < 1:
        return 0
    return best


class Probe:
    """One worker and at most one pending snapshot; fall back immediately."""
    def __init__(self, score, *, enabled=False, wait_for_conversion=True, ttl=0.150):
        self._score = score
        self._enabled = enabled
        self._ttl = ttl
        self._wait_for_conversion = wait_for_conversion
        self._cv = threading.Condition()
        self._serial = 0
        self._pending = self._ready = None
        self._seen = ()
        self._deadline = None
        self._closed = False
        self._worker = threading.Thread(target=self._run, daemon=True)
        self._worker.start()

    def update(self, left="", reading="", candidates=(), *, private=False, selected=False):
        """Call on input, commit, or focus change; initial list is untouched."""
        candidates = tuple(candidates)
        eligible = (
            self._enabled and not private and not selected and
            0 < len(left) <= 40 and 0 < len(reading) <= 32 and
            JAPANESE.fullmatch(left) and JAPANESE.fullmatch(reading) and
            2 <= len(candidates) <= 12 and
            len({c.value for c in candidates}) == len(candidates) and
            all(0 < len(c.value) <= 48 and JAPANESE.fullmatch(c.value) for c in candidates)
        )
        with self._cv:
            if self._closed:
                raise RuntimeError("closed")
            self._serial += 1
            self._seen = candidates
            self._ready = None
            self._deadline = time.monotonic() + self._ttl if eligible else None
            self._pending = ((self._serial, self._deadline, left, reading, candidates)
                             if eligible else None)
            self._cv.notify_all()
            return self._serial, candidates

    def convert(self, left="", reading="", candidates=(), *, private=False, selected=False):
        """Explicit conversion; typing suggestions use update() and never wait."""
        serial, original = self.update(left, reading, candidates, private=private,
                                       selected=selected)
        if not self._wait_for_conversion:
            return serial, original
        with self._cv:
            while not self._closed and serial == self._serial:
                if self._ready is not None:
                    return serial, self._ready
                if self._deadline is None:
                    break
                remaining = self._deadline - time.monotonic()
                if remaining <= 0:
                    break
                self._cv.wait(remaining)
        return serial, original

    def result(self, serial, *, selected=False):
        """Read-only lookup. A selected list is never changed."""
        with self._cv:
            if serial != self._serial:
                return None
            return self._ready if not selected and self._ready is not None else self._seen

    def close(self):
        with self._cv:
            self._closed = True
            self._pending = self._ready = None
            self._seen = ()
            self._cv.notify_all()
        self._worker.join(timeout=2)

    def _run(self):
        while True:
            with self._cv:
                self._cv.wait_for(lambda: self._closed or self._pending is not None)
                if self._closed:
                    return
                serial, deadline, left, reading, candidates = self._pending
                self._pending = None
            if time.monotonic() >= deadline:
                continue
            try:
                values = [c.value for c in candidates]
                with_left, without_left = self._score(left, reading, values)
                index = (pick(with_left, without_left)
                         if len(with_left) == len(without_left) == len(candidates) else 0)
            except Exception:
                index = 0
            order = candidates[index:index + 1] + candidates[:index] + candidates[index + 1:]
            with self._cv:
                if not self._closed and serial == self._serial and time.monotonic() < deadline:
                    self._ready = order
                    self._cv.notify_all()
