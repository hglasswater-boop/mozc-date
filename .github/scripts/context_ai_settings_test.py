"""Check that the Windows context AI settings and persisted defaults agree."""

from pathlib import Path
import re
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[2]


class ContextAiSettingsTest(unittest.TestCase):
    def test_timeout_bounds_match_engine_and_default(self):
        root = ET.parse(ROOT / "src/gui/config_dialog/config_dialog.ui")
        tabs = root.find(".//widget[@name='configDialogTabWidget']")
        conversion = tabs.find("widget[@name='contextModelTab']")
        date = tabs.find("widget[@name='dateTab']")
        self.assertEqual(conversion.findtext("attribute[@name='title']/string"), "変換")
        for name in ("contextModelCheckBox", "contextModelWaitCheckBox",
                     "contextModelTimeoutSpinBox"):
            self.assertIsNotNone(conversion.find(f".//widget[@name='{name}']"), name)
            self.assertIsNone(date.find(f".//widget[@name='{name}']"), name)
        self.assertIsNotNone(date.find(".//widget[@name='dateConversionCheckBox']"))
        spin = conversion.find(".//widget[@name='contextModelTimeoutSpinBox']")
        proto = (ROOT / "src/protocol/config.proto").read_text(encoding="utf-8")
        engine = (ROOT / "src/engine/context_ai_conversion.h").read_text(encoding="utf-8")
        default_ms = int(re.search(
            r"mozc_date_context_model_timeout_ms = \d+ \[default = (\d+)\]", proto
        )[1])
        bounds = re.search(r"clamp\(ms, (\d+), (\d+)\)", engine)
        for name, ms in (("minimum", int(bounds[1])), ("maximum", int(bounds[2])),
                         ("value", default_ms)):
            seconds = float(spin.findtext(f"property[@name='{name}']/double"))
            self.assertAlmostEqual(seconds * 1000, ms)


if __name__ == "__main__":
    unittest.main()
