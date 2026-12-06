"""Offline preview using frozen Windows candidate lists, not the OS input method."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from unittest.mock import patch

import ranker

HERE = Path(__file__).resolve().parent
MODEL_BYTES = 73_871_936
MODEL_HASH = "29c223d4c23327b80fd13ebb5ab2555057a46317997d5da391584ffbef0db673"

def verify_model(model):
    if not model.is_file() or model.stat().st_size != MODEL_BYTES:
        raise ValueError("model file missing or wrong size; see README")
    with model.open("rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != MODEL_HASH:
            raise ValueError("unexpected model SHA-256; see README")

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("model", type=Path)
    p.add_argument("--runner", type=Path, default=HERE / "context_replay.exe")
    p.add_argument("--check", action="store_true", help="verify key smoke cases")
    args = p.parse_args()
    verify_model(args.model)
    lines = [line.split("\t") for line in (HERE / "examples.tsv").read_text(encoding="utf-8").splitlines()]
    examples = [(left, kana, frozenset(gold.split("|")), tuple(words))
                for _, left, kana, gold, *words in lines]
    weights = json.loads((HERE / "calibration.json").read_text(encoding="utf-8"))["coefficients"]
    # Windows' process code page can differ from the UTF-8 runner pipe.
    run = ranker.subprocess.run
    def utf8_run(*a, **kw):
        return run(*a, **kw, encoding="utf-8", errors="replace", timeout=120)
    with patch.object(ranker, "SAFE", re.compile(r"[ぁ-ゖァ-ヺー々一-龯。]+")), \
         patch.object(ranker.subprocess, "run", side_effect=utf8_run):
        rows = ranker.rescore(examples, str(args.runner.resolve()), str(args.model.resolve()))
    outputs = {}
    print("左の文脈\t読み\tMozcの先頭候補\tSmall試作の先頭候補")
    for left, kana, gold, words, features in rows:
        if not features:
            raise RuntimeError(f"scorer returned no usable result: {kana}")
        _, changed = ranker.choices(features, weights)
        outputs[left, kana] = changed
        print(left, kana, words[0], changed, sep="\t")
    if args.check:
        inputs = []
        expected_indices = []
        for i, (left, kana, gold, words, features) in enumerate(rows):
            pool = [w for w, _ in features]
            if pool != list(words):
                raise RuntimeError("preview fixture is not a contiguous valid pool")
            inputs.append("\t".join((str(i), left, kana, *pool)))
            expected_indices.append(pool.index(outputs[left, kana]))
        native = subprocess.run(
            [str(args.runner.resolve()), str(args.model.resolve()), "--rank"],
            input="\n".join(inputs) + "\n", encoding="utf-8",
            check=True, capture_output=True, timeout=120,
        )
        expected_output = [f"{i}\t{idx}" for i, idx in enumerate(expected_indices)]
        if native.stdout.splitlines() != expected_output:
            raise RuntimeError("C++ and reference Python rankings differ")
        print(f"Native C++ ranking matched Python on {len(inputs)} cases")
        expected = {
            ("看板は壁に固定した。反対側にも", "たてる"): "立てる",
            ("庭に新しい物置が要る。反対側にも", "たてる"): "建てる",
            ("市に支払う税金がある。今月中に", "おさめる"): "納める",
        }
        if not all(outputs.get(k) == v for k, v in expected.items()):
            raise SystemExit("reference examples did not match")

if __name__ == "__main__":
    main()
