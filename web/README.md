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

For WASM PGO, use Emscripten 7.0.1, put UTF-8 `.txt` files in `train/`, and build with `HANVI_WASM_PGO=1`. The build remembers this setting until you set `HANVI_WASM_PGO=0`. Delete `cmake-build-wasm/pgo` to retrain after changing the converter.

For non-ASCII training filenames on Windows, use a Ninja executable that reports UTF-8 from `ninja -t wincodepage`.

## Deploy

Serve `dist/` over HTTPS. The PWA caches the app, WebAssembly, OpenCC data, and `dict.db.gz` for offline use. The browser stores dictionary edits in OPFS and keeps tabs in sync with Web Locks and `BroadcastChannel`.
