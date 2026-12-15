"""Check the staged MSI's model bytes and its installed scorer ABI."""
import ctypes
import hashlib
from pathlib import Path
import sys

root = Path(sys.argv[1]).resolve()
dll = root / "mozc_date_context_ai.dll"
model = root / "mozc_date_context_small.gguf"
notices = root / "mozc_date_context_notices.txt"
expected = "29c223d4c23327b80fd13ebb5ab2555057a46317997d5da391584ffbef0db673"
with model.open("rb") as f:
    assert hashlib.file_digest(f, "sha256").hexdigest() == expected
assert "CC BY-SA 4.0" in notices.read_text(encoding="utf-8")
library = ctypes.CDLL(str(dll))
v1 = library.MozcDateRankContextV1
v2 = library.MozcDateRankContextV2
for api in (v1, v2):
    api.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p,
                    ctypes.POINTER(ctypes.c_char_p), ctypes.c_uint]
    api.restype = ctypes.c_uint

def score(left, reading, words, api=v2):
    a = (ctypes.c_char_p * len(words))(*(w.encode() for w in words))
    return api(str(model).encode(), left.encode(), reading.encode(), a, len(a))
candidates = ["立てる", "建てる", "たてる"]
assert score("庭に新しい物置が要る。反対側にも", "たてる", candidates) == 1
assert score("看板は壁に固定した。反対側にも", "たてる", candidates) == 0
assert score("", "たてる", candidates) == ctypes.c_uint(-1).value
assert score("", "たてる", candidates, v1) == 0
# Distinct initial tokens with shared okurigana, followed by a mixed
# ending that must use whole-candidate scoring. Keep switching contexts.
assert score("家を", "たてる", [*candidates, "点てる"]) == 1
assert score("ファイルに", "かくが", ["核が", "角が", "各が", "書くが"]) == 3
assert score("ブレーキが", "きく", ["聞く", "聴く", "効く"]) == 2
assert score("旗を", "たてる", [*candidates, "点てる"]) == 0
print("MSI payload model, notices, DLL ABIs, and 8 native smoke checks verified.")
