import { loadNovelHandles, storeNovelHandle } from './recentNovels'

interface NovelSource {
  name: string
  handle?: FileSystemFileHandle
}

// Each open source holds a lock for its lifetime. The lock disappears on tab close or crash,
// even if the handle in IndexedDB survives. Keep the name in the lock for File-only opens.
const lockPrefix = 'hanvi-open-novel:'
let currentSource: NovelSource | undefined
let currentKey: string | undefined
let releaseSource: (() => void) | undefined

export function setOpenNovelSource(source: NovelSource | undefined) {
  releaseSource?.()
  currentSource = source
  currentKey = undefined
  releaseSource = undefined
  if (!source || !navigator.locks) return

  const key = lockPrefix + crypto.randomUUID() + ':' + source.name
  currentKey = key
  const released = new Promise<void>((resolve) => { releaseSource = resolve })
  void navigator.locks.request(key, async () => {
    if (source.handle) await storeNovelHandle(key, source.handle)
    await released
  }).then(() => {
    if (source.handle) void storeNovelHandle(key)
  }).catch(() => {})
}

window.addEventListener('pagehide', () => releaseSource?.())
window.addEventListener('pageshow', (event) => {
  if (event.persisted) setOpenNovelSource(currentSource)
})

async function matchesSource(target: FileSystemFileHandle, source: NovelSource): Promise<boolean> {
  if (source.handle) {
    try {
      return await target.isSameEntry(source.handle)
    } catch {
      // A browser unable to compare the handles still exposes their names.
    }
  }
  return target.name.toLowerCase() === source.name.toLowerCase()
}

export async function checkAppendTarget(target: FileSystemFileHandle) {
  const blocked = () => new Error('This file is open as a source novel. Choose a different file to append the translation.')
  if (currentSource && await matchesSource(target, currentSource)) throw blocked()
  if (!navigator.locks) return

  // Read handles before the lock snapshot. A lock acquired since the read can use its name,
  // and a handle whose lock is gone can be cleaned up without affecting an open tab.
  const handles = await loadNovelHandles()
  const { held } = await navigator.locks.query()
  const open = new Set((held ?? []).flatMap(({ name }) => name?.startsWith(lockPrefix) ? [name] : []))
  for (const key of handles.keys()) {
    if (key.startsWith(lockPrefix) && !open.has(key)) void storeNovelHandle(key)
  }
  for (const key of open) {
    if (key === currentKey) continue
    const name = key.slice(key.indexOf(':', lockPrefix.length) + 1)
    if (await matchesSource(target, { name, handle: handles.get(key) })) throw blocked()
  }
}
