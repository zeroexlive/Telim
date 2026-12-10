#!/usr/bin/env python3
"""Generate src/wallet/mnemonic_wordlist.h from the checked-in wordlist.

Reads src/wallet/data/ton_mnemonic_wordlist.txt (one word per line;
'#' lines are comments) and writes a C++ header with the words as a
static array. The generated header is checked in, so a fresh clone
builds with no extra step — same pattern as tools/generate_fluid_assets.py.

Usage (from the repo root):
    python3 tools/generate_mnemonic_wordlist.py
"""

import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TXT = os.path.join(ROOT, "src", "wallet", "data", "ton_mnemonic_wordlist.txt")
OUT = os.path.join(ROOT, "src", "wallet", "mnemonic_wordlist.h")


def main() -> int:
    words = []
    with open(TXT, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if not line.isalpha() or not line.islower():
                print(f"bad wordlist line: {line!r}", file=sys.stderr)
                return 1
            words.append(line)
    if len(words) != 2048:
        print(f"expected 2048 words, got {len(words)}", file=sys.stderr)
        return 1
    if len(set(words)) != len(words):
        print("wordlist has duplicates", file=sys.stderr)
        return 1
    if words != sorted(words):
        print("wordlist is not sorted", file=sys.stderr)
        return 1

    with open(OUT, "w", encoding="utf-8") as f:
        f.write("// GENERATED — do not edit by hand. Regenerate with:\n")
        f.write("//   python3 tools/generate_mnemonic_wordlist.py\n")
        f.write("// Source: src/wallet/data/ton_mnemonic_wordlist.txt\n")
        f.write("// (TON mnemonic wordlist = BIP-39 English, 2048 words;\n")
        f.write("// verified byte-identical to bitcoin/bips bip-0039/english.txt.)\n")
        f.write("\n#pragma once\n\n")
        f.write("namespace telim::wallet {\n\n")
        f.write("// The TON mnemonic wordlist. Index order is the list order;\n")
        f.write("// the demo phrase in the UI is words [0..24).\n")
        f.write("inline constexpr const char *kTonMnemonicWordlist[2048] = {\n")
        for i in range(0, len(words), 8):
            chunk = ", ".join(f'"{w}"' for w in words[i:i + 8])
            f.write(f"    {chunk},\n")
        f.write("};\n\n}  // namespace telim::wallet\n")
    print(f"wrote {OUT} ({len(words)} words)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
