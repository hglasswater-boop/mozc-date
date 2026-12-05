"""Single-entry cache prototype for no-context model scores; no I/O."""
from dataclasses import dataclass
import math
from threading import Lock
from time import monotonic

@dataclass(frozen=True)
class Signature:
    model_sha: str
    reading: str
    # Identity and value, in the order scored. Never mix candidate lists.
    items: tuple[tuple[int, str], ...]

class BaselineCache:
    def __init__(self, clock=monotonic, ttl=0.5):
        self._now = clock
        self._ttl = ttl
        self._lock = Lock()
        self._generation = 0
        self._signature = None
        self._ready = None

    def request(self, signature=None, *, protected=False):
        """Pass None on focus/commit/reset; never cache protected fields/lists."""
        if protected:
            signature = None
        with self._lock:
            if signature is None or signature != self._signature:
                self._generation += 1
                self._ready = None
                self._signature = signature
            return self._generation if signature is not None else None

    def accept(self, generation, signature, scores):
        scores = tuple(tuple(row) for row in scores)
        if (not scores or len(scores) != len(signature.items) or
            any(len(r)!=2 or not all(math.isfinite(v) for v in r) for r in scores)):
            return False
        with self._lock:
            if generation != self._generation or signature != self._signature:
                return False
            self._ready = (self._now()+self._ttl, scores)
            return True

    def get(self, signature):
        with self._lock:
            if signature == self._signature and self._ready:
                expiry, scores = self._ready
                if self._now() < expiry:
                    return scores
                self._ready = None
            return None
