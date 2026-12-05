import math
import unittest
from ranker import choices, fit, teacher, windows

class RankerTest(unittest.TestCase):
    def test_choices_use_context_and_fixed_margin(self):
        zero=(0.,)*7
        weights=[1., 1., 1., 1., 0., 0., 0.]
        self.assertEqual(choices([("核が", zero), ("書くが",(.5,.3,.4,.3,0,0,0))],weights),
                         ("書くが","書くが"))
        self.assertEqual(choices([("核が", zero), ("書くが",(.02,.01,.01,.01,0,0,0))],weights),
                         ("核が","核が"))
        self.assertEqual(choices([], weights), (None,None))

    def test_fitting_and_dataset_separation(self):
        train=list(teacher("teacher-train.tsv"))
        test=list(teacher("teacher-test.tsv"))
        self.assertFalse({x[1] for x in train} & {x[1] for x in test})
        self.assertTrue(all(set(words)&gold for _,_,gold,words in train+test))
        weights=fit([("左","きょう",{"今日"},("京","今日"),
                      [("京",(0,)*7),("今日",(1,)*7)])])
        self.assertTrue(all(math.isfinite(x) and x>0 for x in weights))

if __name__=="__main__":
    unittest.main()
