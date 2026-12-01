# Hanvi

Chinese-to-Vietnamese reader and converter inspired by QuickTranslator.

- **Desktop** reads novels and edits dictionary entries, namesets, and individual translations.
- **HanviCLI** converts files in parallel. Use `-s greedy` for longest-match segmentation.
- **Web** is an installable offline reader. [Open Hanvi Web](https://hanvi-app.pages.dev/) · [Build the web app](web/README.md)

## Build desktop and CLI

Use CMake 3.29+, a C++23 compiler, and Qt 6. Desktop builds also require Qt Network Authorization.
Desktop builds on Linux also need Qt DBus, pkg-config, and the libsecret development package (`libsecret-1-dev` on Ubuntu).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="/path/to/Qt"
cmake --build build --config Release
```

See the [core guide](core/README.md) for integration and benchmarks.

For profile-guided optimization (PGO), put UTF-8 `.txt` files in `train/` and configure a native Clang Release build with `llvm-profdata` available. CMake retrains when the texts or `dict.db` change. Delete `build/pgo` to retrain after code changes. Set `-DHANVI_PGO=OFF` to disable PGO.

## Desktop updates

Nightly builds check for updates on startup. Use **Check for updates** in the app menu to install and restart on Windows or Linux, or to save an archive. Installation preserves your working dictionary and its Drive sync state.

## Google Drive dictionary sync

Enable the Drive API in Google Cloud and add `https://www.googleapis.com/auth/drive.appdata` to OAuth consent. Create both OAuth clients in the same project to share a dictionary across desktop and web.

- **Desktop.** Create a **Desktop app** client. In **Google Drive Sync**, enter its ID and secret, then click **Connect Google Drive**. Hanvi saves the credentials in `settings.json`. For temporary testing without saved credentials, set `HANVI_GOOGLE_DESKTOP_CLIENT_ID` and `HANVI_GOOGLE_DESKTOP_CLIENT_SECRET` at launch.
- **Web.** Create a **Web application** client, add the site to **Authorized JavaScript origins**, and enter its ID in **Google Drive Sync**.

Use **Publish to Drive** to create or update the private dictionary copy. Connected sessions check on focus and once a minute while active. If a replacement would overwrite edits, you can export the copy first.

Hanvi compresses Drive uploads with zstd and reads existing SQLite copies. Update desktop and web before publishing a compressed copy.

Desktop saves the Drive sign-in in the system keyring. Reconnect after restarting if the keyring is unavailable or you use the web app.

## Data sources

The segmentation weights combine jieba’s `dict.txt` (MIT, copyright (c) 2013 Sun Junyi) with corpus counts and high-PMI words from jnext (Apache-2.0). [jieba](https://github.com/fxsjy/jieba) · [jnext/chinese_word_frequency](https://huggingface.co/datasets/jnext/chinese_word_frequency)
