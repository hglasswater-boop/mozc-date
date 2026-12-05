import threading
import time
import unittest
from async_rerank_probe import Candidate, Probe

BASE = (Candidate("切る", 12), Candidate("着る", 30))
GOOD = ((-4, -4), (-1, -1)), ((-1, -1), (-2, -2))


class Tests(unittest.TestCase):
    def trial(self, score, **kwargs):
        probe = Probe(score, **kwargs)
        self.addCleanup(probe.close)
        return probe

    def test_switch_and_original_metadata(self):
        off = self.trial(lambda *_: GOOD)
        on = self.trial(lambda *_: GOOD, enabled=True, ttl=1)
        _, original = off.update("コートを", "きる", BASE)
        serial, immediate = on.update("コートを", "きる", BASE)
        self.assertEqual(immediate, original)
        until = time.monotonic() + 0.6
        while on.result(serial) == BASE and time.monotonic() < until:
            time.sleep(.001)
        self.assertIs(on.result(serial)[0], BASE[1])
        self.assertEqual(on.result(serial, selected=True), BASE)

    def test_discards_old_focus_or_private(self):
        entered, release, finished = (threading.Event() for _ in range(3))
        def score(*_):
            entered.set()
            release.wait(timeout=.5)
            finished.set()
            return GOOD
        p = self.trial(score, enabled=True)
        old, _ = p.update("コートを", "きる", BASE)
        self.assertTrue(entered.wait(.5))
        new, _ = p.update("コートを", "きる", BASE, private=True)
        release.set()
        self.assertTrue(finished.wait(.5))
        p.close()
        self.assertIsNone(p.result(old))
        self.assertEqual(p.result(new), ())

    def test_explicit_conversion_waits_by_default(self):
        def score(*_):
            time.sleep(.02)
            return GOOD
        p = self.trial(score, enabled=True)
        _, first = p.convert("コートを", "きる", BASE)
        self.assertEqual(first, tuple(reversed(BASE)))
        _, first = p.update("コートを", "きる", BASE)
        self.assertEqual(first, BASE)

    def test_conversion_no_wait_starts_with_original(self):
        release = threading.Event()
        def score(*_):
            release.wait(timeout=.5)
            return GOOD
        p = self.trial(score, enabled=True, wait_for_conversion=False)
        _, first = p.convert("コートを", "きる", BASE)
        release.set()
        self.assertEqual(first, BASE)

    def test_conversion_wait_deadline_falls_back(self):
        release = threading.Event()
        def score(*_):
            release.wait(timeout=.5)
            return GOOD
        p = self.trial(score, enabled=True, ttl=.025)
        serial, first = p.convert("コートを", "きる", BASE)
        release.set()
        self.assertEqual(first, BASE)
        self.assertEqual(p.result(serial), BASE)

    def test_new_input_cancels_old_wait(self):
        entered, release = threading.Event(), threading.Event()
        returned = []
        def score(*_):
            entered.set()
            release.wait(timeout=.8)
            return GOOD
        p = self.trial(score, enabled=True, ttl=.6)
        caller = threading.Thread(target=lambda: returned.append(
            p.convert("コートを", "きる", BASE)[1]))
        caller.start()
        self.assertTrue(entered.wait(.4))
        p.update()
        caller.join(.25)
        release.set()
        self.assertEqual(returned, [BASE])

    def test_timeout_and_fail_open(self):
        calls = []
        def score(*_):
            calls.append(True)
            time.sleep(.04)
            return GOOD
        p = self.trial(score, enabled=True, ttl=.015)
        serial, original = p.update("コートを", "きる", BASE)
        time.sleep(.06)
        self.assertEqual(p.result(serial), original)
        self.assertEqual(calls, [True])
        f = self.trial(lambda *_: (_ for _ in ()).throw(ValueError()), enabled=True)
        serial, original = f.update("コートを", "きる", BASE)
        time.sleep(.01)
        self.assertEqual(f.result(serial), original)

    def test_ignores_disabled_private_selected_and_mixed(self):
        calls = []
        for enabled, left, extra in ((False, "コートを", {}),
                                     (True, "コートを", {"private": True}),
                                     (True, "コートを", {"selected": True}),
                                     (True, "2026年に", {})):
            p = self.trial(lambda *_: calls.append(True), enabled=enabled)
            serial, original = p.update(left, "きる", BASE, **extra)
            self.assertEqual(p.result(serial), original)
        self.assertEqual(calls, [])


if __name__ == "__main__":
    unittest.main()
