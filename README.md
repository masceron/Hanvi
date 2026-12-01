# Hanvi
A Chinese-Vietnamese conversion tool inspired by QuickTranslator, designed to function as a drop-in replacement.

## Components
* **Hanvi**: The desktop application (Qt 6). The UI mimics QuickTranslator with integrated tools for editing phrases and names.
* **HanviCLI**: A command-line tool optimized for parallel batch conversions (`-s greedy` segments by longest match).
* **Hanvi Web**: Installable offline-capable PWA running the C++ core via WebAssembly in a Web Worker, paired with a React UI. See https://hanvi-app.pages.dev/

## Compiling

### Desktop & CLI
Requires Qt 6 and a C++23 compiler.

```bash
cmake -B build -S . -DCMAKE_PREFIX_PATH=[YOUR_QT_PATH]
cmake --build build --config Release
```

### Web
Requires Node.js, CMake, and [emsdk](https://emscripten.org/docs/getting_started/downloads.html).

```bash
cd web
npm install
npm run build     # builds WASM core, tsc, and bundles web/dist
npm run preview   # or: npm run dev
```

See [web/README.md](web/README.md) for architecture and deployment details.

### Google Drive dictionary sync

**Google Drive Sync** in the app menu uses one private `dict.db` in the connected account's Drive.
Use **Publish to Drive** to send local edits. Connected sessions check Drive on focus and once a
minute while active. When a replacement would discard edits, the prompt offers to export the
copy being replaced. Choose **Export local copy** before applying a download or **Export Drive
copy** before publishing over a changed Drive copy. Then choose whether to proceed with the replacement.

Publish from one device to create the shared file, then connect your other devices. On Windows
Hanvi saves the connection in Credential Manager. Web and Linux sessions connect again after
restarting, and the browser may also ask you to reconnect when its access token expires.

To set up sync, enable the Drive API in a Google Cloud project and configure OAuth consent for
`https://www.googleapis.com/auth/drive.appdata`. Use OAuth clients from the same project to share
the dictionary across desktop and web.

- **Desktop.** Create a **Desktop app** OAuth client. Enter its ID and secret in **Google Drive
  Sync** and click **Connect Google Drive**. Hanvi saves the pair in its existing local
  `settings.json`. Desktop builds use Qt Network Authorization and ship without OAuth credentials.
  For temporary testing, `HANVI_GOOGLE_DESKTOP_CLIENT_ID` and `HANVI_GOOGLE_DESKTOP_CLIENT_SECRET`
  also work in the launch environment when no desktop credentials have been saved.
- **Web.** Create a **Web application** OAuth client and add the site's origin to its **Authorized
  JavaScript origins**. Enter its client ID in **Google Drive Sync** and click **Connect Google
  Drive** to save it in this browser. Site operators can optionally supply a default public client
  ID through `VITE_GOOGLE_CLIENT_ID` at build time.

### Profile-guided optimization (Clang only)
Put UTF-8 `.txt` files in `train/` (ignored by git, any folder depth) and Clang Release builds optimize for them. Configuring builds an instrumented benchmark in `<build>/pgo`, converts the texts once and compiles everything with the resulting profile; without texts in `train/` the build is the usual one.

Configuring trains again when the texts or `dict.db` change, which rebuilds everything. Code changes keep the old profile; delete `<build>/pgo` to retrain after changing the core. `-DHANVI_PGO=OFF` turns it off.

## Data sources
`dict.db`'s `segment_weights` table, used by *Segment by Word Frequency* mode, is built by `tools/build_segment_list.py` and `tools/import_segment_weights.py` from [jieba](https://github.com/fxsjy/jieba)'s `dict.txt` (MIT License, Copyright (c) 2013 Sun Junyi) re-scored and supplemented with high-PMI words from [jnext/chinese_word_frequency](https://huggingface.co/datasets/jnext/chinese_word_frequency) (Apache-2.0 License).
