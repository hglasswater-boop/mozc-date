from datetime import date
from pathlib import Path
import tempfile
import unittest

from overlay_preview import OverlayPreview
from trend_preview import write_atomic

class OverlayTest(unittest.TestCase):
    def test_append_never_replaces_and_respects_protection(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d)/"preview.json"
            day = date(2026,12,3)
            write_atomic(path, {
              "format":1, "state":"preview-only", "as_of":"2026-12-03",
              "expires_on":"2026-12-24",
              "entries":[{"reading":"こんしゅう", "word":"今週", "wikidata":"Q1"},
                         {"reading":"こんしゅう", "word":"金州", "wikidata":"Q2"}]})
            overlay = OverlayPreview()
            self.assertTrue(overlay.refresh(path, day))
            base = ("今週", "今秋")
            self.assertEqual(overlay.append("こんしゅう", base, day, protected=False),
                             ("今週", "今秋", "金州"))
            self.assertEqual(overlay.append("こんしゅう", base, day, protected=True), base)
            path.write_text("{}")
            self.assertFalse(overlay.refresh(path, day))
            self.assertEqual(overlay.append("こんしゅう", base, day, protected=False)[-1], "金州")
            self.assertEqual(overlay.append("こんしゅう", base, date(2026,12,24),
                                            protected=False), base)

if __name__ == "__main__":
    unittest.main()
