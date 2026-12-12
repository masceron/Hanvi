# Hanvi

Chinese-to-Vietnamese reader and converter inspired by QuickTranslator.

- **Desktop** reads novels and edits dictionary entries, namesets, and individual translations.
- **HanviCLI** converts files in parallel. Use `-s greedy` for longest-match segmentation.
- **Web** is an installable offline reader. [Open Hanvi Web](https://hanvi-app.pages.dev/) · [Build the web app](web/README.md)

## Build desktop and CLI

Use CMake 3.29+, a C++23 compiler, and Qt 6. Desktop builds also require Qt Network Authorization and Qt Linguist Tools.
Desktop builds on Linux also need Qt DBus, pkg-config, and the libsecret development package (`libsecret-1-dev` on Ubuntu).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="/path/to/Qt"
cmake --build build --config Release
```

See the [core guide](core/README.md) for integration and benchmarks.

For profile-guided optimization (PGO), put UTF-8 `.txt` files in `train/` and configure a native Clang Release build with `llvm-profdata` available. CMake retrains when the texts or `dict.db` change. Delete `build/pgo` to retrain after code changes. Set `-DHANVI_PGO=OFF` to disable PGO.

## Google Drive dictionary sync

Enable the Drive API in Google Cloud and add `https://www.googleapis.com/auth/drive.appdata` to OAuth consent. Create both OAuth clients in the same project to share a dictionary across desktop and web.

Publishing keeps the five newest Drive versions, including copies from the old archive list. **Use Drive copy** loads the newest. Open **Drive versions** to use, download, or delete a specific copy. Update all clients to see newly published versions.

Open **Recent Novels → Drive novels → Sync recent novels** to upload the available recent texts and reading states. On another device, choose a saved copy to resume. Hanvi creates a local copy for offline reading and keeps each device’s saved state on Drive. Local fixes and chapter titles take precedence when they conflict. **Delete from Drive** removes that text version and its synced reading states.

## Acknowledgments

The weighted dictionary segmentation in Chivi’s translation engine inspired Hanvi’s frequency mode. [qt_v1 by NPN](https://github.com/chi-vi/qt_v1)

The segmentation weights combine jieba’s `dict.txt` (MIT, copyright (c) 2013 Sun Junyi) with corpus counts and high-PMI words from jnext (Apache-2.0). [jieba](https://github.com/fxsjy/jieba) · [jnext/chinese_word_frequency](https://huggingface.co/datasets/jnext/chinese_word_frequency)
