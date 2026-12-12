import type { ReadingScroll, TokenOverride } from './core/types'
import { normalizePageLength } from './core/paginate'

const HISTORY_KEY = 'hanvi.recentNovels'
const LIMIT = 10

export interface RecentNovel {
  fingerprint: string
  name: string
  page: number
  pageLength: number
  nameSetId: number
  scroll: ReadingScroll
  overrides: TokenOverride[]
  sourceOffset?: number
}

export async function fingerprintText(text: string): Promise<string> {
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(text))
  return Array.from(new Uint8Array(digest), (byte) => byte.toString(16).padStart(2, '0')).join('')
}

export function loadRecentNovels(): RecentNovel[] {
  try {
    const history: RecentNovel[] = JSON.parse(localStorage.getItem(HISTORY_KEY) ?? '[]')
    if (Array.isArray(history)) {
      return history.filter((entry) => typeof entry?.fingerprint === 'string' &&
        typeof entry.name === 'string' && Number.isInteger(entry.page) && entry.page >= 0 &&
        Number.isInteger(entry.nameSetId) && Array.isArray(entry.overrides) && entry.scroll)
        .slice(0, LIMIT)
        .map((entry) => ({ ...entry, pageLength: normalizePageLength(entry.pageLength) }))
    }
  } catch {
    // Reading still works if local storage is unavailable.
  }
  return []
}

function writeHistory(history: RecentNovel[]) {
  try {
    localStorage.setItem(HISTORY_KEY, JSON.stringify(history))
  } catch {
    // Reading still works if local storage is unavailable.
  }
}

export function rememberRecentNovel(novel: RecentNovel) {
  const history = [novel, ...loadRecentNovels().filter((entry) => entry.fingerprint !== novel.fingerprint)]
  writeHistory(history.slice(0, LIMIT))
  for (const entry of history.slice(LIMIT)) {
    void storeNovelHandle(entry.fingerprint)
    void storeNovelText(entry.fingerprint)
  }
}

export function saveReadingProgress(novel: RecentNovel) {
  const history = loadRecentNovels()
  const index = history.findIndex((entry) => entry.fingerprint === novel.fingerprint)
  // Updating progress must not re-add a removed novel or change the order.
  if (index === -1) return
  history[index] = { ...novel, name: history[index].name }
  writeHistory(history)
}

export function removeRecentNovel(fingerprint: string) {
  writeHistory(loadRecentNovels().filter((entry) => entry.fingerprint !== fingerprint))
  void storeNovelHandle(fingerprint)
  void storeNovelText(fingerprint)
}

type LocalFileHandle = FileSystemFileHandle & {
  requestPermission?: (options: { mode: 'read' | 'readwrite' }) => Promise<PermissionState>
}

export function pickTextFileHandle(description: string): Promise<LocalFileHandle[]> | undefined {
  const pickerWindow = window as Window & {
    showOpenFilePicker?: (options: { types: { description: string; accept: Record<string, string[]> }[] }) =>
      Promise<LocalFileHandle[]>
  }
  return pickerWindow.showOpenFilePicker?.({
    types: [{ description, accept: { 'text/plain': ['.txt'] } }],
  })
}

const FILE_STORE = 'files'
const TEXT_STORE = 'texts'
let dbPromise: Promise<IDBDatabase> | undefined

function openHandleStore() {
  return dbPromise ??= new Promise<IDBDatabase>((resolve, reject) => {
    const request = indexedDB.open('hanvi.recentNovelHandles', 2)
    request.onupgradeneeded = () => {
      if (!request.result.objectStoreNames.contains(FILE_STORE)) request.result.createObjectStore(FILE_STORE, { keyPath: 'fingerprint' })
      request.result.createObjectStore(TEXT_STORE)
    }
    request.onsuccess = () => resolve(request.result)
    request.onerror = () => reject(request.error)
  })
}

export async function loadNovelText(fingerprint: string): Promise<string | undefined> {
  try {
    const db = await openHandleStore()
    return await new Promise((resolve, reject) => {
      const request = db.transaction(TEXT_STORE).objectStore(TEXT_STORE).get(fingerprint)
      request.onsuccess = () => resolve(request.result as string | undefined)
      request.onerror = () => reject(request.error)
    })
  } catch {
    return undefined
  }
}

export async function storeNovelText(fingerprint: string, text?: string) {
  try {
    const db = await openHandleStore()
    await new Promise<void>((resolve, reject) => {
      const transaction = db.transaction(TEXT_STORE, 'readwrite')
      transaction.oncomplete = () => resolve()
      transaction.onabort = () => reject(transaction.error)
      const store = transaction.objectStore(TEXT_STORE)
      if (text !== undefined) store.put(text, fingerprint)
      else store.delete(fingerprint)
    })
  } catch {
    // Keep file-based reading available if browser storage is unavailable.
  }
}

export async function loadNovelHandles(): Promise<Map<string, LocalFileHandle>> {
  try {
    const db = await openHandleStore()
    return await new Promise((resolve, reject) => {
      const request = db.transaction(FILE_STORE).objectStore(FILE_STORE).getAll()
      request.onsuccess = () => resolve(new Map(request.result.map((entry) => [entry.fingerprint, entry.handle])))
      request.onerror = () => reject(request.error)
    })
  } catch {
    return new Map()
  }
}

export async function storeNovelHandle(fingerprint: string, handle?: FileSystemFileHandle) {
  try {
    const db = await openHandleStore()
    const store = db.transaction(FILE_STORE, 'readwrite').objectStore(FILE_STORE)
    if (handle) store.put({ fingerprint, handle })
    else store.delete(fingerprint)
  } catch {
    // The user can select the file again wherever persistent file access is unavailable.
  }
}
