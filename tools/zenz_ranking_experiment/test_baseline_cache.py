import unittest
from baseline_cache import BaselineCache, Signature

SOURCE = Signature("small", "かく", ((1,"書く"),(2,"描く")))
OVERRIDES = [
    Signature("xsmall", "かく", SOURCE.items),
    Signature("small", "かいた", SOURCE.items),
    Signature("small", "かく", SOURCE.items[::-1]),
    Signature("small", "かく", ((5,"書く"),(6,"描く"))),
]
SCORES = ((-8.,-4.),(-9.,-4.5))

class CacheTest(unittest.TestCase):
    def test_store_only_for_exact_order_key_model_and_identity(self):
        cache=BaselineCache()
        ticket=cache.request(SOURCE)
        self.assertTrue(cache.accept(ticket,SOURCE,SCORES))
        self.assertEqual(cache.get(SOURCE), SCORES)
        for other in OVERRIDES:
            self.assertIsNone(cache.get(other))
        self.assertFalse(cache.accept(ticket,SOURCE,SCORES[:1]))
        self.assertFalse(cache.accept(ticket,SOURCE,((float("nan"), 0.), SCORES[1])))

    def test_invalidate_and_ignore_late_or_protected_results(self):
        cache=BaselineCache()
        old=cache.request(SOURCE)
        self.assertIsNone(cache.request(SOURCE,protected=True))
        self.assertFalse(cache.accept(old,SOURCE,SCORES))
        self.assertIsNone(cache.get(SOURCE))
        new=cache.request(SOURCE)
        self.assertNotEqual(old,new)
        self.assertIsNone(cache.request())
        self.assertFalse(cache.accept(new,SOURCE,SCORES))

    def test_short_lifetime(self):
        t=[0.]
        cache=BaselineCache(clock=lambda:t[0])
        ticket=cache.request(SOURCE)
        self.assertTrue(cache.accept(ticket,SOURCE,SCORES))
        self.assertEqual(cache.get(SOURCE),SCORES)
        t[0]=0.51
        self.assertIsNone(cache.get(SOURCE))
