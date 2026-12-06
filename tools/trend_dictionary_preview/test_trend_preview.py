import datetime
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from trend_preview import build, entry, main, reading, write_atomic

def claim(text, **extra):
    return {"rank":"normal", "mainsnak":{"snaktype":"value",
            "datavalue":{"type":"string", "value":text}}, **extra}

def entity(name, *claims):
    return {"sitelinks":{"jawiki":{"title":name}}, "labels":{"ja":{"value":name}},
            "claims":{"P1814":list(claims)}}

class TrendTest(unittest.TestCase):
    def test_normalizes_only_kana(self):
        self.assertEqual(reading("ﾌｼﾞ ｻﾝ"), "ふじさん")
        self.assertIsNone(reading("フジ\tサン"))
        self.assertIsNone(reading("ABC"))

    def test_only_matching_title_and_single_clean_reading(self):
        self.assertEqual(entry("Q1", entity("富士山", claim("フジサン")), {"富士山"}),
                         {"word":"富士山", "reading":"ふじさん", "wikidata":"Q1"})
        self.assertIsNone(entry("Q1", entity("富士山", claim("ちがう")),
                                {"富士山 (作品)"}))
        self.assertIsNone(entry("Q1", entity("富士山", claim("ふじさん"),
                                            claim("ふじやま")), {"富士山"}))
        self.assertIsNone(entry("Q1", entity("富士山",
                                            claim("ふじさん", qualifiers={"P1":[]})),
                                {"富士山"}))

    def test_public_signal_is_only_a_filter(self):
        calls = []
        def get(url):
            calls.append(url)
            if "/12/03" in url:
                items = [{"article":"富士山", "rank":5}, {"article":"東京", "rank":6}]
            elif "/11/26" in url:
                items = [{"article":"富士山", "rank":80}, {"article":"東京", "rank":4}]
            else:
                return {"entities":{"Q1":entity("富士山", claim("ふじさん")),
                                    "Q2":entity("東京", claim("とうきょう"))}}
            return {"items":[{"articles":items}]}
        output = build(datetime.date(2026,12,3), get)
        self.assertEqual(len(calls), 3)
        self.assertEqual([r["word"] for r in output["entries"]], ["富士山"])
        self.assertEqual(output["state"], "preview-only")

    def test_failed_file_swap_keeps_last_snapshot(self):
        with tempfile.TemporaryDirectory() as root:
            out = Path(root)/"snapshot.json"
            write_atomic(out, {"version":1})
            with patch("trend_preview.os.replace", side_effect=OSError):
                with self.assertRaises(OSError):
                    write_atomic(out, {"version":2})
            self.assertEqual(json.loads(out.read_text()), {"version":1})
            self.assertEqual(list(Path(root).iterdir()), [out])

    def test_failed_live_cli_never_leaves_an_uploadable_replacement(self):
        with tempfile.TemporaryDirectory() as root:
            out = Path(root) / "trend-preview.json"
            argv = ["trend_preview.py", "--date", "2026-12-03", "--output", str(out)]
            with patch("sys.argv", argv), patch("trend_preview.build", side_effect=ValueError("maxlag")):
                with self.assertRaisesRegex(ValueError, "maxlag"):
                    main()
                self.assertFalse(out.exists())

                previous = b'{"previous":true}\n'
                out.write_bytes(previous)
                with self.assertRaisesRegex(ValueError, "maxlag"):
                    main()
                self.assertEqual(out.read_bytes(), previous)

if __name__ == "__main__":
    unittest.main()
