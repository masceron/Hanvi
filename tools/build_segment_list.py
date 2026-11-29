"""Builds a modern Simplified Chinese word-frequency list for import_segment_weights.py.

Combines jieba's curated vocabulary (https://github.com/fxsjy/jieba, MIT) with modern corpus
counts from jnext/chinese_word_frequency (https://huggingface.co/datasets/jnext/chinese_word_frequency,
Apache-2.0, seq_monkey_data / 6.56B words):
1. Re-scores all jieba/dict.txt words using jnext Hanzi counts (clamping rarer entries that fall
   below jnext's >=19 cutoff to the cutoff floor so unseen_weight stays consistent).
2. Adds high-PMI Hanzi words from jnext that jieba missed (filtering out HMM collocation noise).
   When --dict is given, new additions are restricted to entries present in phrases/names, avoiding
   Traditional Chinese duplicates and keeping dict.db compact.

usage: python3 -I tools/build_segment_list.py <output.txt> [--dict dict.db]
"""
import argparse
import math
import os
import re
import sqlite3
import tempfile
import urllib.request

JIEBA_URL = "https://raw.githubusercontent.com/fxsjy/jieba/master/jieba/dict.txt"
JNEXT_19_URL = (
    "https://huggingface.co/datasets/jnext/chinese_word_frequency/"
    "resolve/main/seq_monkey_data/word_counter_19_more.tsv"
)
HAN_RE = re.compile(r"^[\u4e00-\u9fff]+$")


def fetch(url: str, dest: str) -> str:
    if os.path.exists(dest):
        return dest
    os.makedirs(os.path.dirname(os.path.abspath(dest)), exist_ok=True)
    tmp = dest + ".part"
    print(f"Downloading {url} -> {dest}")
    req = urllib.request.Request(url, headers={"User-Agent": "Hanvi-tools/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp, open(tmp, "wb") as out:
        while chunk := resp.read(1024 * 64):
            out.write(chunk)
    os.replace(tmp, dest)
    return dest


def load_jieba(path: str) -> dict[str, int]:
    counts: dict[str, int] = {}
    with open(path, encoding="utf-8-sig") as f:
        for line in f:
            parts = line.split()
            if len(parts) < 2:
                continue
            word = parts[0]
            try:
                count = int(float(parts[1]))
            except ValueError:
                continue
            if count > 0 and word:
                counts[word] = counts.get(word, 0) + count
    return counts


def load_jnext_han(path: str) -> dict[str, int]:
    counts: dict[str, int] = {}
    with open(path, encoding="utf-8-sig") as f:
        next(f, None)  # header: word\tfrequency
        for line in f:
            parts = line.rstrip("\r\n").split("\t")
            if len(parts) < 2:
                continue
            word = parts[0]
            if not HAN_RE.match(word):
                continue
            try:
                count = int(parts[1])
            except ValueError:
                continue
            if count > 0:
                counts[word] = count
    return counts


def best_proper_split_weight(
    word: str, weights: dict[str, int], unseen_w: int
) -> int:
    # Exact DP mirror of Dictionary::composed_weight, restricted to proper sub-cuts (< len(word)).
    n = len(word)
    best = [0] * (n + 1)
    for p in range(n - 1, -1, -1):
        b = unseen_w + best[p + 1]
        max_end = n - 1 if p == 0 else n
        for end in range(p + 1, max_end + 1):
            sub = word[p:end]
            if sub in weights:
                b = max(b, weights[sub] + best[end])
        best[p] = b
    return best[0]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("output", help="Output frequency list path (word<TAB>count)")
    parser.add_argument("--dict", dest="dict_db", help="Optional dict.db to filter new words to known entries")
    parser.add_argument("--cache-dir", default=os.path.join(tempfile.gettempdir(), "hanvi-segment-cache"), help="Directory for cached source files")
    parser.add_argument("--jieba-dict", help="Local jieba dict.txt path (skips download)")
    parser.add_argument("--jnext-tsv", help="Local jnext word_counter_19_more.tsv path (skips download)")
    parser.add_argument("--min-count", type=int, default=100, help="Minimum jnext count for new words (default: 100)")
    parser.add_argument("--min-pmi", type=int, default=600, help="Minimum PMI (x100 ln) for new words (default: 600)")
    args = parser.parse_args()

    jieba_path = args.jieba_dict or fetch(JIEBA_URL, os.path.join(args.cache_dir, "jieba_dict.txt"))
    jnext_path = args.jnext_tsv or fetch(JNEXT_19_URL, os.path.join(args.cache_dir, "word_counter_19_more.tsv"))

    jieba_counts = load_jieba(jieba_path)
    jnext_counts = load_jnext_han(jnext_path)
    jnext_total = sum(jnext_counts.values())
    floor_count = min(jnext_counts.values())
    unseen_w = round(100 * math.log(floor_count / jnext_total))

    print(f"jieba: {len(jieba_counts)} words")
    print(f"jnext (Han >= {floor_count}): {len(jnext_counts)} words, {jnext_total} total tokens, floor={unseen_w}")

    allowed_extra: set[str] | None = None
    if args.dict_db:
        db = sqlite3.connect(f"file:{args.dict_db}?mode=ro", uri=True)
        allowed_extra = {k for (k,) in db.execute("SELECT original FROM phrases UNION SELECT original FROM names")}
        db.close()

    # Re-score jieba's curated lexicon with jnext counts (flooring rarer entries at floor_count).
    merged: dict[str, int] = {}
    rescored = 0
    for word in jieba_counts:
        if word in jnext_counts:
            merged[word] = jnext_counts[word]
            rescored += 1
        else:
            merged[word] = floor_count

    jnext_weights = {w: round(100 * math.log(c / jnext_total)) for w, c in jnext_counts.items()}

    # Add high-PMI words missed by jieba.
    added = 0
    pool = (jnext_counts.keys() & allowed_extra) if allowed_extra is not None else jnext_counts.keys()
    for word in pool:
        if word in merged or len(word) < 2:
            continue
        count = jnext_counts[word]
        if count < args.min_count:
            continue
        pmi = jnext_weights[word] - best_proper_split_weight(word, jnext_weights, unseen_w)
        if pmi >= args.min_pmi:
            merged[word] = count
            added += 1

    print(f"Merged: {len(merged)} words ({rescored} jieba re-scored, {len(merged) - rescored - added} floored, {added} high-PMI added)")

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "w", encoding="utf-8") as out:
        for word, count in sorted(merged.items(), key=lambda kv: (-kv[1], kv[0])):
            out.write(f"{word}\t{count}\n")
    print(f"Wrote {args.output}")


if __name__ == "__main__":
    main()
