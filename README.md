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

## Desktop updates

Nightly builds check for updates on startup. Use **Check for updates** in the app menu to install and restart on Windows or Linux, or to save an archive. Installation preserves your working dictionary and its Drive sync state.

Hanvi verifies nightly updates with an Ed25519 key built into the app. Install the first signed nightly manually to get that key. If an installation is interrupted, Hanvi restores the previous files the next time it starts. If Hanvi cannot start, run the executable inside `.hanvi-update-*/Hanvi/` with `--recover-update`.

To publish nightlies, generate a signing key on a trusted machine and print its public key as hex.

```sh
openssl genpkey -algorithm Ed25519 -out hanvi-update-private.pem
openssl pkey -in hanvi-update-private.pem -pubout -outform DER | tail -c 32 | od -An -v -tx1 | tr -d '[:space:]'
```

Set the repository variable `HANVI_UPDATE_PUBLIC_KEY` to the hex output. Create a `desktop-release` GitHub Actions environment restricted to the default branch and add the PEM as its `HANVI_UPDATE_SIGNING_KEY` secret. Keep the private key outside the repository.

## Google Drive dictionary sync

Enable the Drive API in Google Cloud and add `https://www.googleapis.com/auth/drive.appdata` to OAuth consent. Create both OAuth clients in the same project to share a dictionary across desktop and web.

## Acknowledgments

The weighted dictionary segmentation in Chivi’s translation engine inspired Hanvi’s frequency mode. [qt_v1 by NPN](https://github.com/chi-vi/qt_v1)

The segmentation weights combine jieba’s `dict.txt` (MIT, copyright (c) 2013 Sun Junyi) with corpus counts and high-PMI words from jnext (Apache-2.0). [jieba](https://github.com/fxsjy/jieba) · [jnext/chinese_word_frequency](https://huggingface.co/datasets/jnext/chinese_word_frequency)
