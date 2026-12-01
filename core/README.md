# Hanvi core

`CoreLogic` is the C++23 dictionary and conversion engine. It aligns Chinese, Sino-Vietnamese, and Vietnamese text at the token level and builds without Qt.

## Embed the core

Link your CMake target against `CoreLogic`. Include headers from the repository root.

```cmake
target_link_libraries(YourTarget PRIVATE CoreLogic)
```

Ship `dict.db` and OpenCC’s `t2s.json` with its dictionaries (`TSPhrases.ocd2`, `TSCharacters.ocd2`, `TSCharactersExt.ocd2`, and `CJK_Compatibility_Ideographs.ocd2`). By default, the core looks for `opencc/t2s.json` and then `t2s.json` relative to the working directory.

```cpp
#include <iostream>
#include "core/converter.h"
#include "core/dict.h"

int main() {
    hanvi::init_opencc("opencc/t2s.json");
    hanvi::load_dict("dict.db");

    const auto text = hanvi::normalize_text_utf8("北京");
    std::cout << hanvi::convert_plain_utf8(text) << '\n';
    return hanvi::close_db() ? 0 : 1;
}
```

`load_dict()` blocks by default. With a callback, conversion can start after the callback fires. It runs on a worker thread where supported and inline otherwise. `reload_dict()` refreshes the in-memory dictionary, and `load_name_set(-1)` clears the active nameset.

For UTF-16 input, use `normalize_text()` and call `convert_plain()` for plain text or `convert()` for an aligned document. Use `find_token()`, `find_token_position()`, and `get_text_range()` for reader selections. [Conversion API](converter.h) · [Aligned document](aligned_document.h) · [Unicode utilities](unicode_utils.h)

## Pagination and occurrence overrides

`paginate(text, min_length)` returns views into the input and cuts at the next newline after each target length. Keep the input alive while using the views. A grammar rule that crosses a page break can produce different output.

Anchor each override to a token’s UTF-16 offset in the full normalized text and its `cn` value. Pass the page start as `text_offset`. Overrides apply to matching non-rule tokens and can use an empty `vn` to omit a word.

```cpp
std::vector<hanvi::TokenOverride> fixes{
    {.offset = token.offset, .cn = token.cn, .vn = u"Minh Minh"},
};
auto page_document = hanvi::convert(page, nullptr, {.entries = fixes, .text_offset = page_start});
auto export_text = hanvi::convert_plain(full_text, nullptr, {.entries = fixes});
```

`stale_overrides` lists indices of overrides inside the converted range that no longer match. Overrides can be passed in any order.

## Dictionary access

- Use `io_*` for live edits so SQLite and the in-memory dictionary stay in sync. Serialize edits and reloads with conversion. Pass `-1` for global entries and a nameset ID for book-specific entries. [Editing API](io.h)
- Use `db_*` for queries and offline changes. Use the core’s APIs for all live database access. [Database API](db.h)
- Phrase meanings are ordered and separated by `\x1F`. Use `StringView::isNull()` to tell a missing entry from an empty translation.
- SQLite uses a rollback journal with foreign keys enabled. Use `is_dictionary_db()` to validate a file, `save_db_copy()` to snapshot it, and `export_db()` to share a copy without edit history. [Dictionary API](dict.h)

Inspect the shipped schema with `sqlite3 dict.db .schema`.

## Segmentation

- **Greedy** takes the longest match from the left, with lookahead for names and longer overlaps.
- **Frequency** scores the whole line using word weights and a per-word penalty. Active nameset entries take priority. Ties prefer the Greedy boundary, then the longest candidate.

Frequency is the default when `segment_weights` is available. Set `hanvi::segmentation = hanvi::Segmentation::Greedy` to choose Greedy. Entries without a listed weight inherit the score of their best decomposition. `segment_settings` stores the fallback weight for unseen characters.

To rebuild weights from the repository root, close Hanvi and run the following. The importer backs up `dict.db` and checks entry coverage.

```sh
python -I tools/build_segment_list.py segment-list.txt --dict dict.db
python -I tools/import_segment_weights.py segment-list.txt dict.db
```

## Compare segmentation

Configure with `-DHANVI_BUILD_BENCH=ON` and build `HanviSegDiff` and `HanviBench`. Run from the repository root, using your build directory in the commands.

```sh
build/HanviSegDiff --opencc build/opencc/t2s.json --out build/segdiff --trace-line 3 novel.txt
build/HanviSegDiff --opencc build/opencc/t2s.json --out build/segdiff --check bench/conversion_corpus.tsv
build/HanviBench --segmentation both --rounds 7 novel.txt
```

The trace uses 1-based line numbers and UTF-16 offsets within the normalized line. The corpus check compares both modes’ aligned and plain output against baselines and verifies aligned source spans. `HanviBench` reports paired timings and per-mode output hashes.

See [Hanvi Web](../web/README.md) for the WebAssembly build and browser storage.
