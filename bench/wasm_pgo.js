Module.preRun = [() => {
  const fs = require('node:fs')
  // Keep SQLite and the OpenCC data in MEMFS. Mount the corpus and profile output on the host.
  FS.writeFile('/dict.db', fs.readFileSync('dict.db'))
  FS.mkdir('/opencc')
  for (const name of fs.readdirSync('opencc')) {
    FS.writeFile('/opencc/' + name, fs.readFileSync('opencc/' + name))
  }
  FS.mkdir('/train')
  FS.mount(NODEFS, { root: fs.realpathSync(process.env.HANVI_PGO_CORPUS) }, '/train')
  FS.mkdir('/profiles')
  FS.mount(NODEFS, { root: process.cwd() }, '/profiles')
  ENV.LLVM_PROFILE_FILE = '/profiles/bench.profraw'
}]
