# CoreLogic (Hanvi Core Engine)

`CoreLogic` is a high-performance, standalone C++23 translation and text alignment engine for Chinese-to-Vietnamese translation. It powers the Hanvi reader and CLI tools, and is designed to be easily embedded into custom frontends (e.g., Qt/QML, WebAssembly, or CLI/server daemons).

---

## 1. Key Characteristics

- **Zero Framework Dependencies**: No dependencies on Qt or OS-specific GUI toolkits. Standard C++23 only.
- **Embedded Storage**: Uses an embedded SQLite 3 database (`dict.db`) via SQLite's native C API with a rollback journal.
- **Traditional-to-Simplified Support**: Bundles OpenCC for accurate conversion from Traditional to Simplified Chinese before processing.
- **Synchronized Multi-Role Alignment**: Provides token-level alignment between Chinese source text, Sino-Vietnamese readings (Hán Việt), and Vietnamese translations.
- **High Performance**: In-memory prefix Trie with custom TextArena block allocator; processes millions of characters in hundreds of milliseconds.

---

## 2. CMake Integration

Add `CoreLogic` to your target in `CMakeLists.txt`:

```cmake
target_link_libraries(YourTarget PRIVATE CoreLogic)
```

`CoreLogic` exports its include directories, so nothing else is needed. The build requires CMake 3.29+ and a **C++23** compiler (regularly built with GCC 16 and Clang 23; older versions are untested). Include paths are rooted at the repository directory:

```cpp
#include "core/converter.h"
#include "core/dict.h"
#include "core/aligned_document.h"
#include "core/io.h"
#include "core/unicode_utils.h"
```

---

## 3. Required Runtime Assets

Any application running `CoreLogic` must provide access to two asset groups:

1. **`dict.db`**:
   The SQLite database operates with `PRAGMA foreign_keys = ON; PRAGMA journal_mode = DELETE;` (WAL needs shared memory that not every target, such as browsers, provides; opening a WAL-mode file converts it) and contains these tables:
   - `phrases`: `(original TEXT PRIMARY KEY, translated TEXT) WITHOUT ROWID` — Multi-word dictionary definitions (`\x1F` / ASCII Unit Separator `0x1F` separated for multiple ordered meanings, where the first meaning is the default).
   - `names`: `(original TEXT PRIMARY KEY, translated TEXT) WITHOUT ROWID` — Proper noun dictionary definitions.
   - `sv_readings`: `(original CHAR(1) PRIMARY KEY, translated TEXT) WITHOUT ROWID` — Character-by-character Sino-Vietnamese readings (Hán Việt). Loaded in memory by `char32_t` code points (supporting BMP and surrogate pairs).
   - `punctuations`: `(original CHAR(1) PRIMARY KEY, normalized CHAR(1)) WITHOUT ROWID` — Mapping Chinese full-width punctuations (e.g., `，`, `。`, `！`, `？`, `：`) to standard Latin equivalents.
   - `grammar_rules`: `(original_start, original_end, translated_start, translated_end, PRIMARY KEY(original_start, original_end)) WITHOUT ROWID` — Multi-part grammatical transformation rules (handling split patterns like `被...` or `把...`).
   - `name_sets`: `(id INTEGER PRIMARY KEY AUTOINCREMENT, title TEXT UNIQUE NOT NULL COLLATE NOCASE)` — User-defined per-novel character name sets.
   - `name_set_entries`: `(original TEXT NOT NULL, translated TEXT NOT NULL, set_id INTEGER, PRIMARY KEY(set_id, original), FOREIGN KEY(set_id) REFERENCES name_sets(id) ON DELETE CASCADE) WITHOUT ROWID` — Book-specific name translations associated with a `name_sets.id`.
   - `variants`: `(original TEXT PRIMARY KEY, canonical TEXT NOT NULL) WITHOUT ROWID` — Mapping variant, archaic, or non-standard Chinese characters to canonical Simplified equivalents. Used during text normalization and as a fallback lookup for Sino-Vietnamese readings.
   - `segment_weights` (optional): `(original TEXT PRIMARY KEY, weight INTEGER NOT NULL) WITHOUT ROWID` — How likely each common word is: `round(100 × ln(p))`, from [jieba](https://github.com/fxsjy/jieba)'s word frequencies (MIT). It holds all of jieba's words, not only the entries, so a word added later gets its weight too.
   - `segment_settings` (optional): `(name TEXT PRIMARY KEY, value INTEGER NOT NULL) WITHOUT ROWID` — Written with `segment_weights`. `unseen_weight` is what a character no weighted word covers weighs: as much as the list's rarest word, so it suits whichever frequency list the weights came from (−1800, about jieba's, when absent). To switch to another list, run `tools/import_segment_weights.py <list> dict.db` again with the app closed: it backs the database up, refuses lists that cover far fewer entries than the current one, and touches nothing else. Filled by `tools/import_segment_weights.py`; see [Word segmentation](#g-word-segmentation-coreconverterh). A dictionary without it still loads and converts greedily.

2. **OpenCC Assets** (`t2s.json` and `*.ocd2` dictionaries):
   - `t2s.json` (OpenCC configuration file)
   - `TSPhrases.ocd2`
   - `TSCharacters.ocd2`
   - `TSCharactersExt.ocd2`
   - `CJK_Compatibility_Ideographs.ocd2`

   *Lookup strategy*:
   - Frontends pass the location with `hanvi::init_opencc("path/to/t2s.json")`; the core has no platform-specific way to find its own install folder (the desktop app and CLI pass `<exe dir>/opencc/t2s.json`).
   - If unconfigured, it falls back to `./opencc/t2s.json` or `./t2s.json` relative to the current working directory.

---

## 4. Architecture & String Encodings

- **Internal Encoding (UTF-16)**:
  `CoreLogic` operates internally on `std::u16string` and `std::u16string_view`. Because BMP characters (standard Chinese and Latin characters) occupy exactly one 16-bit code unit, this avoids multi-byte scanning overhead.
- **External UTF-8 Convenience APIs**:
  High-level UTF-8 wrappers (`convert_plain_utf8`, `normalize_text_utf8`, `to_simplified_chinese_utf8`) are provided for CLI tools and other UTF-8 frontends.
- **`StringView` Null vs. Empty Semantics**:
  Dictionary translations can be valid but **empty** (e.g. grammatical particle `的` translating to `""` to omit it in certain contexts).
  - `view.isNull()` $\rightarrow$ Checks `data() == nullptr` (entry does not exist).
  - `view.empty()` / `view.isEmpty()` $\rightarrow$ Checks `size() == 0` (entry exists, but translation is empty string).
  - `view.split(char16_t sep)` $\rightarrow$ Utility returning `std::vector<StringView>` slices (e.g. `view.split(u'\x1F')` to unpack multi-meaning phrases without copying string memory).

---

## 5. API Reference & Code Examples

### A. Lifecycle & Dictionary Management (`core/dict.h`)

All dictionary queries access in-memory data structures loaded from `dict.db`.

```cpp
#include "core/dict.h"

// 1. Initialize and load dictionaries (blocking / synchronous)
hanvi::load_dict("path/to/dict.db");

// (Optional) Explicitly configure OpenCC t2s.json path
// If not called, automatically searches standard relative and executable paths.
hanvi::init_opencc("path/to/opencc/t2s.json");

// Or asynchronous with a callback:
hanvi::load_dict("path/to/dict.db", []() {
    // Called on a detached worker thread once the Trie & maps are loaded
    // (or inline, after loading, on targets without threads).
    // Do not convert text before this fires.
});

// 2. Select an active novel nameset (pass -1 to disable)
hanvi::load_name_set(active_nameset_id);

// 3. Inspect available novel namesets
for (const auto& [id, title] : hanvi::name_sets) {
    // id: int
    // title: std::u16string
}

// 4. Reload dictionaries (e.g. after mass external updates)
hanvi::reload_dict([]() {
    // Refresh complete
});

// 5. Shutdown and release SQLite connection
hanvi::close_db();
```

---

### B. Plain Text Conversion (`core/converter.h`)

Ideal for bulk conversion, chapter exports, and background translation jobs.

```cpp
#include "core/converter.h"

// --- UTF-8 API (convenient for CLI / UTF-8 frontends) ---
std::string raw_chinese = "伴随着房门突然被推开的响动...";

// Step 1: Normalize (converts Traditional -> Simplified Chinese & fixes full-width punctuation)
std::string normalized = hanvi::normalize_text_utf8(raw_chinese);

// Step 2: Convert to Vietnamese plain text
// (optional progress callback triggered every 2500 processed characters,
//  synchronously on the calling thread)
std::string vietnamese = hanvi::convert_plain_utf8(normalized, [](int chars_done) {
    // update progress bar
});

// --- UTF-16 API (zero conversion overhead) ---
std::u16string u16_raw = u"伴随着房门突然被推开的响动...";
std::u16string u16_norm = hanvi::normalize_text(u16_raw);
std::u16string u16_vn   = hanvi::convert_plain(u16_norm, nullptr);
```

---

### C. Interactive / Token-Aligned Conversion (`core/aligned_document.h`)

Ideal for interactive reader frontends where tapping on a Vietnamese or Chinese word highlights its corresponding translation and allows looking up alternative meanings.

```cpp
#include "core/converter.h"
#include "core/aligned_document.h"

// Produces a tokenized, aligned document
std::shared_ptr<hanvi::AlignedDocument> doc = hanvi::convert(u16_normalized_text);

// Traverse paragraphs and aligned tokens
for (size_t p = 0; p < doc->paragraphs.size(); ++p) {
    const auto& paragraph = doc->paragraphs[p];
    for (size_t t = 0; t < paragraph.tokens.size(); ++t) {
        const hanvi::Token& tok = paragraph.tokens[t];

        uint32_t id    = tok.id;                  // Unique sequential token ID (1-based)
        const auto& cn = tok.cn;                  // Original Chinese word/phrase
        const auto& sv = tok.sv;                  // Sino-Vietnamese reading (Hán Việt)
        const auto& vn = tok.vn;                  // Vietnamese translated meaning
        uint32_t at    = tok.offset;              // UTF-16 offset of cn in the full text
        bool is_rule   = tok.is_rule();           // Matched a grammatical rule?
        bool space     = tok.has_trailing_space;  // Recommended trailing space
        bool edited    = tok.overridden;          // vn comes from a TokenOverride
    }
}

// Token Lookups & Text Ranges:
// 1. Find token by its ID:
const hanvi::Token* tok = doc->find_token(token_id);

// 2. Find paragraph/token index position:
std::optional<hanvi::DocumentPosition> pos = doc->find_token_position(token_id);

// 3. Extract formatted text for a selected range:
hanvi::DocumentSelection selection{
    .start = { .paragraph = 0, .token = 0 },
    .end   = { .paragraph = 0, .token = 10 }
};

std::u16string vn_text = doc->get_text_range(selection, hanvi::LanguageRole::Vietnamese);
std::u16string cn_text = doc->get_text_range(selection, hanvi::LanguageRole::Chinese);
std::u16string sv_text = doc->get_text_range(selection, hanvi::LanguageRole::SinoVietnamese);
```

#### Per-occurrence overrides

When a word means different things in one text (明明 as a name and as "clearly"), the user can pick a translation for a single occurrence. The frontend keeps the overrides and passes them to every conversion; the core applies them while emitting tokens, so capitalization and spacing follow the replacement. Token boundaries never change.

An override is anchored by the token's UTF-16 offset in the full text and its Chinese text. It applies only while a token still starts there and reads the same `cn`. If a dictionary edit changes the segmentation, the override is reported in `stale_overrides` instead of landing on a different word. Rule tokens (`被...`) are never overridden.

```cpp
std::vector<hanvi::TokenOverride> overrides{
    {.offset = tok.offset, .cn = tok.cn, .vn = u"Minh Minh"}, // vn may be empty to omit the word
};

// A page: offsets stay full-text, text_offset says where the page starts in it.
const size_t page_start = page.data() - full_text.data();
auto doc = hanvi::convert(page, nullptr, {.entries = overrides, .text_offset = page_start});
for (const size_t index: doc->stale_overrides) {
    // overrides[index] lies inside this page but no longer matches a token; usually dropped.
}

// Export: the whole text, with the same overrides.
std::u16string vn = hanvi::convert_plain(full_text, nullptr, {.entries = overrides});
```

`entries` need not be sorted. Overrides outside the converted input are ignored and are never reported as stale. A page's segmentation matches the whole text's, because conversion state resets at each line break and pages end on one. The exception is a grammar rule whose two parts straddle a page break.

---

### D. Dictionary Editing & Persistent CRUD (`core/io.h` vs. `core/db.h`)

- **`core/io.h` (`io_*`)**: High-level transactional CRUD that updates **both** the in-memory Trie/maps and writes the change to `dict.db`. Always use this for interactive editing. The in-memory structures are not locked, so an `io_*` call must not overlap any conversion or another `io_*` call.
- **`core/db.h` (`db_*`)**: Low-level database operations that write directly to `dict.db` without altering in-memory state (useful for offline migrations or CLI batch import tools).

```cpp
#include "core/io.h"

// 1. Add or update a phrase or name:
// - id: -1 for global dictionary, or positive ID for a book-specific nameset
// - priority: hanvi::Priority::PHRASE or hanvi::Priority::NAME
hanvi::io_insert(
    /*id=*/ -1,
    /*key=*/ u"林恩",
    /*value=*/ u"Lâm Ân",
    /*priority=*/ hanvi::Priority::NAME
);

// 2. Reorder translations for a key (the first element becomes the primary meaning):
hanvi::io_reorder(u"的", { u"", u"như thế", u"đích" });

// 3. Remove a specific meaning from an entry:
hanvi::io_remove_meaning(u"测试", u"thử nghiệm");

// 4. Remove an entire entry:
hanvi::io_remove(/*id=*/ -1, u"林恩", hanvi::Priority::NAME);

// 5. Add or update character variant mapping:
hanvi::io_insert_variant(u"羣", u"群");

// 6. Remove a variant mapping:
hanvi::io_remove_variant(u"羣");

// 7. Manage namesets (keeps hanvi::name_sets in sync; failures such as duplicate titles return nullopt / false):
std::optional<int> set_id = hanvi::io_create_name_set(u"My Novel");
hanvi::io_rename_name_set(*set_id, u"My Novel (Vol. 2)");
hanvi::io_import_name_set(u"Imported", entries);  // std::vector<hanvi::Entry>; all-or-nothing
hanvi::io_delete_name_set(*set_id);               // also deactivates it if it was the active set
```

**Frontends must not open `dict.db` themselves** (no QtSql or raw SQLite): a second connection, especially through a second copy of SQLite, can corrupt the database on POSIX systems and bypasses the in-memory state. Read-only queries for editor UIs are provided in `core/db.h`:

```cpp
#include "core/db.h"

// set_id == -1 selects the global table for the priority; otherwise that nameset's entries.
// Substring filter on either column; limit == -1 returns everything from offset.
std::vector<hanvi::Entry> page = hanvi::db_list_entries(-1, hanvi::PHRASE, u"北京", /*offset=*/ 0, /*limit=*/ 200);
int total = hanvi::db_count_entries(set_id, hanvi::NAME);
std::optional<std::u16string> raw = hanvi::db_get_translation(u"测试", hanvi::PHRASE);  // \x1F-separated
std::unordered_map<int, int> counts = hanvi::nameset_db_entry_counts();                 // set id -> entries
```

New queries belong in `core/db.h` (read-only) or `core/io.h` (mutations that also update memory), not in frontend code.

---

### E. Text Pagination (`core/io.h`)

Splits large books or chapter files into manageable page chunks at sentence/newline boundaries:

```cpp
#include "core/io.h"

// Pages input into slices of at least min_length (e.g. 5000 characters)
std::vector<std::u16string_view> pages = hanvi::paginate(u16_novel_text, /*min_length=*/ 5000);

for (std::u16string_view page : pages) {
    // Convert and render page individually
}
```

---

### F. Unicode Utilities (`core/unicode_utils.h`)

Pure C++ utilities for UTF conversions and character classification:

```cpp
#include "core/unicode_utils.h"

// Encodings:
std::u16string u16 = hanvi::to_utf16(utf8_string_view);
std::string   u8   = hanvi::to_utf8(u16_string_view);

// Character classification:
bool is_letter_or_num = hanvi::is_latin_or_digit(u'A');
bool is_quote_opener  = hanvi::is_opener_char(u'“');
bool is_quote_closer  = hanvi::is_closer_char(u'”');

// Case conversion & checks:
char16_t upper = hanvi::to_upper_char16(u'đ'); // Returns u'Đ'
bool is_lower  = hanvi::is_lower_char16(u'â'); // Returns true
```

---

### G. Word Segmentation (`core/converter.h`)

How a line is cut into dictionary entries before translating:

- **Greedy**: the longest entry from the left, with a one-word lookahead for names and longer overlapping entries.
- **Frequency** (default): the likeliest cut of the whole line. Each entry scores its segment weight, minus a fixed penalty per word, so fewer and longer entries win unless the word frequencies say otherwise: an entry's translation was chosen for the whole of it. Name set entries always win. When cuts tie, the planner prefers the boundary Greedy would pick, including its lookahead for names. If that boundary scores lower, the longest tied entry wins.

```cpp
// Frequency is the default when the dictionary has segment_weights; switch to Greedy if needed:
hanvi::segmentation = hanvi::Segmentation::Greedy;
```

Each conversion reads `segmentation` once, when it starts. Only common words carry a weight in `segment_weights`. When it loads, the core gives every other entry the weight of its likeliest cut into weighted words (`Dictionary::compose_weights`). An entry added later (`io_insert`, or undoing a removal) takes its word's weight from the table when it has one, and is composed the same way otherwise. So `手紧握` weighs as `手` + `紧握`, and between overlapping cuts made of the same words, the greedy one stays.

`bench/segdiff.cpp` (`HanviSegDiff`, built with `-DHANVI_BUILD_BENCH=ON`) converts a text both ways and lists every place they differ, most frequent first.

From the repository root, use the benchmark build's OpenCC config to trace one line or check the conversion corpus. Replace `build` with your build directory.

```sh
build/HanviSegDiff --opencc build/opencc/t2s.json --out build/segdiff --trace-line 3 novel.txt
build/HanviSegDiff --opencc build/opencc/t2s.json --out build/segdiff --check bench/conversion_corpus.tsv
```

`--trace-line` converts a single, 1-based input line on its own. It reports offsets within the normalized line in UTF-16 code units, with an exclusive end offset. Nested rows show how the interior of a grammar rule was segmented. Each mode shows the aligned Vietnamese and plain export after the trace.

`--check` compares both outputs in both modes against the current dictionary's baselines and checks that each aligned token maps back to its source span. The corpus records known translation misses and existing spacing differences. Review any baseline change alongside the converter or dictionary change that caused it.

With the same build option, run `HanviBench --segmentation both --rounds 7 <file-or-folder>` to compare export and aligned conversion times using the same normalized texts. The benchmark warms both modes, alternates their order, and reports paired timing differences and per-mode output hashes. Compare each mode's hash across runs with the same dictionary and input.

---

## 6. WebAssembly (Emscripten) Notes

The core is plain C++23 with no platform-specific code, so it builds for WebAssembly unchanged:

- **Build only the core.** Configure with `emcmake cmake -S . -B build-wasm -DCMAKE_BUILD_TYPE=Release`; the desktop app and CLI are switched off automatically. The embind bindings (`web/wasm/`) and the React UI live in `web/`; see [web/README.md](../web/README.md).
- **No threads needed.** The build is single-threaded and meant to run inside a Web Worker, so the page needs no cross-origin isolation headers. Where threads cannot be created, the dictionary loader runs its parts one after another and `load_dict()` with a callback loads inline, then calls it.
- **Exceptions are enabled** (`-fwasm-exceptions`, set in `CompilerOptions.cmake`), since the core and OpenCC catch errors and the thread fallbacks above rely on it.
- **Persisting edits is the caller's job.** The database file lives in Emscripten's in-memory file system. `db_change_count()` tells whether anything changed; `save_db_copy(path)` writes a consistent copy (or read the file itself) to keep in IndexedDB/OPFS and to offer for download and upload, so it can be backed up and shared.
