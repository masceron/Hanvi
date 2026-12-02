# Hanvi Web

The React app calls the single-threaded C++ WebAssembly core through Comlink. [Web Worker](src/core/worker.ts) · [C++ bindings](wasm/)

## Build

Install Node.js and CMake, then activate [emsdk](https://emscripten.org/docs/getting_started/downloads.html). Install Emscripten’s TypeScript dependencies once per SDK installation, then run the build from `web/`.

```sh
npm ci --prefix "$EMSDK/upstream/emscripten"
npm ci
npm run build
npm run preview
```

`npm run build:core` rebuilds WebAssembly. `npm run dev` starts the UI development server. The build generates OpenCC dictionaries when needed.

For WASM PGO, use Emscripten 7.0.1, put UTF-8 `.txt` files in the repository's `train/` directory, and set `HANVI_WASM_PGO=1` during the build. Delete `cmake-build-wasm/pgo` to retrain after changing the converter.

## Deploy

Serve `dist/` over HTTPS. The PWA caches the app, WebAssembly, OpenCC data, and `dict.db.gz` for offline use. The browser stores dictionary edits in OPFS and keeps tabs in sync with Web Locks and `BroadcastChannel`.

Set `VITE_GOOGLE_CLIENT_ID` at build time to supply a default public Web client ID. [Google Drive setup](../README.md#google-drive-dictionary-sync)
