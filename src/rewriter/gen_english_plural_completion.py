#!/usr/bin/env python3
"""Make the English completion suffix flags from the matching ESDB database.

Usage: gen_english_plural_completion.py SCOWL.DB ENGLISH_WORD_DICTIONARY.INC OUTPUT.INC
Use the ESDB revision recorded in the input dictionary. The generated flags
follow its row order and must be regenerated whenever that dictionary changes.
"""
import argparse
import pathlib
import re
import sqlite3


def plural_flags(words, database):
    indices = {word: i for i, word in enumerate(words)}
    # Some combined noun/verb groups use 'ms' for their shared -s form.
    # If the spelling is also a lemma in its own right, don't penalize it
    # based on the derived reading alone (for example, "news").
    matches = database.execute("""
        SELECT DISTINCT lower(d.word), lower(lemma.word)
        FROM words AS d
        JOIN words AS lemma ON d.lemma_id = lemma.word_id
        WHERE d.word_id != d.lemma_id AND d.pos IN ('ns', 'ms')
          AND NOT EXISTS (
              SELECT 1 FROM words AS independent
              WHERE independent.word = lower(d.word)
                AND independent.word_id = independent.lemma_id
          )
    """)
    flags = [0] * ((len(words) + 31) // 32)
    for derived, lemma in matches:
        if derived not in indices or lemma not in indices:
            continue
        for bit, suffix in enumerate(("s", "es")):
            if derived == lemma + suffix:
                i = indices[derived]
                flags[i // 32] |= 1 << ((i % 32) * 2 + bit)
    return flags


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("database", "dictionary", "output"):
        parser.add_argument(arg, type=pathlib.Path)
    args = parser.parse_args()
    source = args.dictionary.read_text(encoding="utf-8")
    revision = re.search(r"^// Source revision: (.+)$", source, re.M)
    words = re.findall(r'^    \{"([^"]+)", [0-9]+\},$', source, re.M)
    expected = re.search(r"^// Entries: ([0-9]+)$", source, re.M)
    if (not revision or not expected or len(words) != int(expected[1])
            or words != sorted(set(words))):
        parser.error("invalid or unsorted generated dictionary")
    if not args.database.is_file():
        parser.error("ESDB database not found")
    with sqlite3.connect(args.database) as database:
        flags = plural_flags(words, database)
    if not any(flags):
        parser.error("no matching plural entries in the ESDB database")
    lines = [
        "// Generated file. Do not edit manually.",
        f"// Source: ESDB/SCOWL (en-wl/wordlist), revision {revision[1]}",
        f"constexpr size_t kPluralCompletionEntryCount = {len(words)};",
        "constexpr uint64_t kPluralCompletionFlags[] = {",
    ]
    for offset in range(0, len(flags), 4):
        lines.append("    " + " ".join(f"0x{v:016x}ULL," for v in flags[offset:offset + 4]))
    lines += ["};", ""]
    args.output.write_text("\n".join(lines), encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
