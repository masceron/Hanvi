import * as Comlink from 'comlink'
import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import { useRegisterSW } from 'virtual:pwa-register/react'
import {
  applyAppearance,
  loadAppearance,
  saveAppearance,
  type AppearanceSettings,
} from './appearance'
import { AppearanceDialog } from './components/AppearanceDialog'
import { BottomBar } from './components/BottomBar'
import { ConfirmDialog } from './components/ConfirmDialog'
import { DictPopup } from './components/DictPopup'
import { DriveSync, type DriveSyncHandle } from './components/DriveSync'
import { editTargetOfTokens, type EditTarget, type Role } from './components/editTarget'
import { EntriesEditor, type EntriesSource } from './components/EntriesEditor'
import { HistoryDialog } from './components/HistoryDialog'
import { Header } from './components/Header'
import { NamesetChooser } from './components/NamesetChooser'
import { NamesetsManager } from './components/NamesetsManager'
import { NovelFixesDialog } from './components/NovelFixesDialog'
import { PasteDialog } from './components/PasteDialog'
import { RecentNovelsDialog } from './components/RecentNovelsDialog'
import { RulePopup } from './components/RulePopup'
import { Workspace, type WorkspaceHandle } from './components/Workspace'
import { convert, core } from './core/client'
import { countChineseChars } from './core/chinese'
import { DEFAULT_PAGE_LENGTH, normalizePageLength, pageContainingOffset, pageStartOffset, paginate } from './core/paginate'
import type { DocumentState, NameSet, ReadingScroll, Rule, Token, TokenOverride } from './core/types'
import { readClipboard, writeClipboard } from './clipboard'
import { copyChapterMarkers, editChapterMarker, loadChapterMarkers, mergeChapterMarkers } from './chapterMarkers'
import type { NovelReadingState } from './core/driveNovels'
import { appendText, download, sanitizeFileNamePart } from './download'
import { expandSelection, selectedChinese, useIsMobileBrowser, type FlatToken, type TokenSelection } from './mobile'
import { checkAppendTarget, setOpenNovelSource } from './openNovelSource'
import {
  fingerprintText, loadNovelHandles, loadNovelText, loadRecentNovels, pickTextFileHandle, rememberRecentNovel,
  removeRecentNovel, saveReadingProgress, storeNovelHandle, storeNovelText, type RecentNovel,
} from './recentNovels'
import { loadFrequencySegmentation, saveFrequencySegmentation } from './segmentation'
import { describeStorage, requestPersistence } from './storage'
import { errorMessage, message, translator, type Message } from './i18n'
import { LocaleContext } from './locale'

type CoreStatus =
  | { state: 'loading' }
  | { state: 'ready'; ms: number }
  | { state: 'error'; message: string }

type Dialog =
  | { kind: 'drive'; novels?: boolean }
  | { kind: 'dict'; text: string; tokens?: Token[]; picks: Map<number, string> }
  | { kind: 'rule'; rule: Rule }
  | { kind: 'entries'; source: EntriesSource }
  | { kind: 'namesets' }
  | { kind: 'history' }
  | { kind: 'novelFixes'; fixes: TokenOverride[] }
  | { kind: 'recentNovels' }
  | { kind: 'appearance' }
  | { kind: 'import'; file: File }
  | { kind: 'reset' }

const SHARE_CACHE = 'hanvi-share-target'
const SHARE_KEY = '/shared-payload'

async function consumeShareTarget(): Promise<{ title: string; text: string } | null> {
  const params = new URLSearchParams(window.location.search)
  const hasShareFlag = params.has('share')
  const paramTitle = params.get('title')?.trim() ?? ''
  const paramText = params.get('text') ?? ''
  const paramUrl = params.get('url') ?? ''

  if (hasShareFlag || paramText || paramUrl) {
    window.history.replaceState({}, '', window.location.pathname)
  }

  if (hasShareFlag && 'caches' in window) {
    try {
      const cache = await caches.open(SHARE_CACHE)
      const res = await cache.match(SHARE_KEY)
      await cache.delete(SHARE_KEY)
      if (res) {
        const data = (await res.json()) as { title?: string; text?: string }
        if (typeof data.text === 'string' && data.text.trim()) {
          return { title: typeof data.title === 'string' ? data.title : '', text: data.text }
        }
      }
    } catch {
      // ignore cache errors
    }
  }

  const combined = [paramText, paramUrl].filter((part) => part.trim()).join('\n')
  if (combined) return { title: paramTitle, text: combined }
  return null
}

const INITIAL_DOCUMENT: DocumentState = {
  title: '',
  fromFile: false,
  text: '',
  pages: [],
  currentPage: 0,
  initialScroll: {},
  pageLength: DEFAULT_PAGE_LENGTH,
  nameSetId: -1,
  chapters: [],
  document: null,
}

async function suggestSaveFileName(title: string, fromFile: boolean): Promise<string> {
  if (!fromFile || !title) {
    const baseName = (title || 'hanvi').replace(/\.txt$/i, '')
    return `${baseName}_vietnamese.txt`
  }

  const lastDot = title.lastIndexOf('.')
  const stem = lastDot > 0 ? title.slice(0, lastDot) : lastDot === 0 ? '' : title
  const ext = lastDot >= 0 && lastDot < title.length - 1 ? title.slice(lastDot + 1) : 'txt'
  if (!stem) return `hanvi_vietnamese.${ext}`
  if (countChineseChars(stem) === 0) return `${stem}_vietnamese.${ext}`

  const normalized = await core.normalize(stem)
  const converted = await core.convertPlain(normalized, [])
  const safe = sanitizeFileNamePart(converted) || sanitizeFileNamePart(stem) || 'hanvi'
  return `${safe}.${ext}`
}

export default function App() {
  const {
    needRefresh: [needRefresh, setNeedRefresh],
    updateServiceWorker,
  } = useRegisterSW({
    onRegisterError(error) {
      console.error('Service worker registration failed:', error)
    },
  })
  const isMobile = useIsMobileBrowser()
  const [coreStatus, setCoreStatus] = useState<CoreStatus>({ state: 'loading' })
  const [nameSets, setNameSets] = useState<NameSet[]>([])
  const [doc, setDoc] = useState<DocumentState>(INITIAL_DOCUMENT)
  const [contentsOpen, setContentsOpen] = useState(false)

  const [activeTokenId, setActiveTokenId] = useState<number | null>(null)
  const [selection, setSelection] = useState<TokenSelection | null>(null)
  const [dialog, setDialog] = useState<Dialog | null>(null)
  const [pasteMode, setPasteMode] = useState<'replace' | 'append' | null>(null)

  // Flattened tokens of the current page in reading order
  const flatTokens = useMemo<FlatToken[]>(() => {
    if (!doc.document) return []
    const result: FlatToken[] = []
    for (let p = 0; p < doc.document.length; p++) {
      const para = doc.document[p]
      for (let t = 0; t < para.length; t++) {
        result.push({ pIdx: p, tIdx: t, token: para[t] })
      }
    }
    return result
  }, [doc.document])

  const selectedTokenIds = useMemo<number[]>(() => {
    if (!selection) return []
    const selected = flatTokens.slice(selection.startIndex, selection.endIndex + 1)
    return [...new Set(selected.map((ft) => ft.token.id))]
  }, [selection, flatTokens])

  const [isMenuOpen, setIsMenuOpen] = useState(false)
  const [isNamesetChooserOpen, setIsNamesetChooserOpen] = useState(false)
  const [appearance, setAppearance] = useState<AppearanceSettings>(loadAppearance)
  const locale = useMemo(() => ({ language: appearance.language, t: translator(appearance.language) }), [appearance.language])
  const { t } = locale
  const textFileLabel = t('Text files')
  const [frequencySegmentation, setFrequencySegmentation] = useState(loadFrequencySegmentation)
  // Whether the loaded dictionary has the segment weights frequency segmentation needs.
  const [segmentationAvailable, setSegmentationAvailable] = useState(false)
  const [dragKind, setDragKind] = useState<'file' | 'text' | null>(null)
  const dragDepth = useRef(0)
  const internalDrag = useRef(false)
  const [isBusy, setIsBusy] = useState(false)
  const [progressPercent, setProgressPercent] = useState(30)
  const [statusMessage, setStatusMessage] = useState<Message>('Loading dictionaries into memory…')

  const [storageNote, setStorageNote] = useState<Message | null>(null)

  const workspaceRef = useRef<WorkspaceHandle>(null)
  const driveSyncRef = useRef<DriveSyncHandle>(null)
  const fileInputRef = useRef<HTMLInputElement>(null)
  const dbInputRef = useRef<HTMLInputElement>(null)
  const savingFile = useRef(false)
  const readingClipboard = useRef(false)
  const [recentNovels, setRecentNovels] = useState<RecentNovel[]>([])
  const [recentHandles, setRecentHandles] = useState<Awaited<ReturnType<typeof loadNovelHandles>> | null>(null)
  const [recentProblem, setRecentProblem] = useState<{ fingerprint: string; message: Message } | null>(null)
  const [revisedNovel, setRevisedNovel] = useState<{ name: string; open: () => void } | null>(null)
  const fileToLocate = useRef<RecentNovel | null>(null)
  const activeReading = useRef<RecentNovel | null>(null)
  const saveReadingTimer = useRef<number | undefined>(undefined)
  const openRequest = useRef(0)
  // Only the latest conversion request may update the document.
  const conversionId = useRef(0)
  // Every conversion tries the occurrence fixes anchored to this text.
  const overrides = useRef<TokenOverride[]>([])
  const reportedStaleFixes = useRef(new WeakSet<TokenOverride>())

  const saveReading = useCallback(() => {
    window.clearTimeout(saveReadingTimer.current)
    saveReadingTimer.current = undefined
    if (activeReading.current) saveReadingProgress({ ...activeReading.current, overrides: overrides.current })
  }, [])

  useEffect(() => {
    const savePending = () => {
      if (saveReadingTimer.current !== undefined) saveReading()
    }
    const saveOnHide = () => {
      if (document.visibilityState === 'hidden') savePending()
    }
    window.addEventListener('pagehide', savePending)
    document.addEventListener('visibilitychange', saveOnHide)
    return () => {
      window.removeEventListener('pagehide', savePending)
      document.removeEventListener('visibilitychange', saveOnHide)
      window.clearTimeout(saveReadingTimer.current)
    }
  }, [saveReading])

  const handleReadingScroll = (role: Role, top: number) => {
    const novel = activeReading.current
    if (!doc.document || !novel || novel.pageLength !== doc.pageLength ||
      novel.page !== doc.currentPage || (novel.scroll[role] ?? 0) === top) return
    novel.scroll = { ...novel.scroll, [role]: top }
    novel.sourceOffset = workspaceRef.current?.topParagraphOffset() ?? pageStartOffset(doc.pages, doc.currentPage)
    window.clearTimeout(saveReadingTimer.current)
    saveReadingTimer.current = window.setTimeout(saveReading, 200)
  }

  const handlePagePositioned = useCallback((page: number, pageLength: number, scroll: ReadingScroll) => {
    const novel = activeReading.current
    if (!novel || (novel.page === page && novel.pageLength === pageLength)) return
    activeReading.current = { ...novel, page, pageLength, scroll, sourceOffset: undefined }
    saveReading()
  }, [saveReading])

  useEffect(() => {
    document.title = doc.title ? `${doc.title} – Hanvi` : 'Hanvi'
  }, [doc.title])

  useEffect(() => {
    applyAppearance(appearance)
    saveAppearance(appearance)
  }, [appearance])

  // Initialize Core and WASM
  useEffect(() => {
    const started = performance.now()
    const sharePromise = consumeShareTarget()

    core
      .init()
      .then(async () => {
        const sets = await core.nameSets()
        setNameSets(sets)
        setSegmentationAvailable(await core.frequencySegmentationAvailable())
        const ms = performance.now() - started
        setCoreStatus({ state: 'ready', ms })
        setProgressPercent(100)
        setStatusMessage(
          (await core.hasStorage())
            ? message('Dictionaries ready in {0}s', (ms / 1000).toFixed(1))
            : 'Dictionaries ready, but this browser cannot store them: edits last until the tab is closed.',
        )
        const shared = await sharePromise
        if (shared) {
          await actionsRef.current.loadText(shared.text, shared.title)
        }
      })
      .catch((error: unknown) => {
        const msg = String(error)
        setCoreStatus({ state: 'error', message: msg })
        setStatusMessage(message('Error loading core: {0}', errorMessage(error)))
      })
  }, [])

  // Converts one page and shows it, unless a newer request has started meanwhile.
  const convertPage = useCallback(async (pages: string[], pageIdx: number) => {
    const id = ++conversionId.current
    // The selection is a range of the page's tokens, which a conversion replaces.
    setSelection(null)
    const text = pages[pageIdx] ?? ''
    if (!text) {
      setDoc((d) => ({ ...d, currentPage: 0, document: null }))
      setIsBusy(false)
      return
    }

    setIsBusy(true)
    setProgressPercent(40)
    setStatusMessage(message('Converting page {0}…', pageIdx + 1))

    try {
      const pageStart = pageStartOffset(pages, pageIdx)
      const { paragraphs, stale } = await convert(text, overrides.current, pageStart)
      if (id !== conversionId.current) return
      setDoc((d) => ({
        ...d,
        currentPage: pageIdx,
        initialScroll: pageIdx === d.currentPage ? d.initialScroll : {},
        initialSourceOffset: pageIdx === d.currentPage ? d.initialSourceOffset : undefined,
        document: paragraphs,
      }))
      setProgressPercent(100)
      const cnChars = countChineseChars(text)
      const count = cnChars === 1 ? message('(1 character)') : message('({0} characters)', cnChars)
      let newlyStale = 0
      for (const fix of stale) {
        if (reportedStaleFixes.current.has(fix) || !overrides.current.includes(fix)) continue
        reportedStaleFixes.current.add(fix)
        newlyStale++
      }
      if (newlyStale > 0) {
        setStatusMessage(
          newlyStale === 1
            ? message('Conversion completed {0}. One saved occurrence fix did not match this page.', count)
            : message('Conversion completed {0}. {1} saved occurrence fixes did not match this page.', count, newlyStale),
        )
      } else {
        setStatusMessage(message('Conversion completed {0}.', count))
      }
      return paragraphs
    } catch (err) {
      setStatusMessage(message('Conversion error: {0}', errorMessage(err)))
    } finally {
      if (id === conversionId.current) setIsBusy(false)
    }
  }, [])

  const showText = useCallback(
    async (text: string, title: string, fromFile: boolean, novel: RecentNovel | null, request: number,
      handle?: FileSystemFileHandle, sourceOffset?: number) => {
      const pageLength = novel?.pageLength ?? doc.pageLength
      const pages = paginate(text, pageLength)
      const initialSourceOffset = sourceOffset === undefined ? undefined : Math.min(Math.max(0, sourceOffset), text.length)
      const currentPage = initialSourceOffset === undefined ? Math.min(novel?.page ?? 0, Math.max(0, pages.length - 1))
        : pageContainingOffset(pages, initialSourceOffset)
      const initialScroll = initialSourceOffset === undefined && currentPage === novel?.page ? novel.scroll : {}
      let nameSetId = novel?.nameSetId ?? doc.nameSetId
      if (novel) {
        const active = await core.activeNameSet()
        if (nameSetId !== -1 && nameSetId !== active && !(await core.nameSets()).some((set) => set.id === nameSetId)) {
          nameSetId = -1
        }
        if (request !== openRequest.current) return false
        if (active !== nameSetId) await core.loadNameSet(nameSetId)
      }
      if (request !== openRequest.current) return false
      setOpenNovelSource(fromFile ? { name: title, handle } : undefined)
      activeReading.current = novel && { ...novel, page: currentPage, nameSetId, scroll: initialScroll }
      overrides.current = novel?.overrides ?? []
      if (activeReading.current) rememberRecentNovel(activeReading.current)
      setActiveTokenId(null)
      setContentsOpen(false)
      const chapters = novel ? loadChapterMarkers(novel.fingerprint) : []
      setDoc({ title, fromFile, text, pages, pageLength, currentPage, initialScroll, initialSourceOffset, nameSetId, chapters, document: null })
      await convertPage(pages, currentPage)
      return request === openRequest.current
    },
    [doc.pageLength, doc.nameSetId, convertPage],
  )

  // Normalize once so the offsets for reading and occurrence fixes stay valid.
  const loadText = useCallback(async (raw: string, title: string, append = false) => {
    const request = ++openRequest.current
    const text = await core.normalize(raw)
    if (request !== openRequest.current) return
    saveReading()
    if (!append || !doc.text) {
      await showText(text, title, false, null, request)
      return
    }

    const separator = doc.text.endsWith('\n') || text.startsWith('\n') || text.startsWith('\r\n') ? '' : '\n'
    const firstContent = text.search(/\S/)
    if (firstContent === -1) return
    const offset = doc.text.length + separator.length + text.lastIndexOf('\n', firstContent) + 1
    const combined = doc.text + separator + text
    const pages = paginate(combined, doc.pageLength)
    const currentPage = pageContainingOffset(pages, offset)
    activeReading.current = null
    setActiveTokenId(null)
    setDoc((current) => ({
      ...current, text: combined, pages, currentPage, initialScroll: {}, initialSourceOffset: offset, document: null,
    }))
    await convertPage(pages, currentPage)
  }, [doc.text, doc.pageLength, saveReading, showText, convertPage])

  // Ctrl+V anywhere but a text field reads the pasted text, like the desktop's Paste shortcut.
  useEffect(() => {
    function handlePaste(e: ClipboardEvent) {
      const target = e.target as HTMLElement | null
      if (target?.closest('input, textarea, .modal-backdrop')) return
      const text = e.clipboardData?.getData('text/plain') ?? ''
      if (!text.trim()) return
      e.preventDefault()
      void loadText(text, '')
    }
    window.addEventListener('paste', handlePaste)
    return () => window.removeEventListener('paste', handlePaste)
  }, [loadText])

  const openLocalNovel = useCallback(async (
    file: File, expected: RecentNovel | null = null, handle?: FileSystemFileHandle,
  ) => {
    const request = ++openRequest.current
    const report = (message: Message) => {
      if (request !== openRequest.current) return
      if (expected) setRecentProblem({ fingerprint: expected.fingerprint, message })
      else setStatusMessage(message)
    }
    const readFailed = () => report(message('Could not read “{0}”.', file.name))
    try {
      const text = await core.normalize(await file.text())
      if (!text.trim()) {
        report(message('“{0}” is empty.', file.name))
        return
      }
      const fingerprint = globalThis.crypto?.subtle ? await fingerprintText(text) : null
      if (request !== openRequest.current) return
      if (expected && !fingerprint) {
        report('The selected file does not match this novel. Its saved position is unchanged.')
        return
      }
      const open = async (revised: boolean) => {
        if (request !== openRequest.current) return
        saveReading()
        const history = loadRecentNovels()
        const previous = expected ? history.find((entry) => entry.fingerprint === expected.fingerprint) : undefined
        if (expected && !previous) {
          report('This novel was removed from Recents.')
          return
        }
        const exact = fingerprint ? history.find((entry) => entry.fingerprint === fingerprint) : undefined
        const reading = revised ? previous : exact
        if (revised && previous && fingerprint) {
          try {
            copyChapterMarkers(previous.fingerprint, fingerprint, text.length)
          } catch {
            report('Could not save chapter markers.')
            return
          }
        }
        const novel = fingerprint ? {
          page: 0, pageLength: doc.pageLength, nameSetId: doc.nameSetId, scroll: {},
          ...reading, fingerprint, name: file.name, overrides: exact?.overrides ?? [],
        } : null
        if (await showText(text, file.name, true, novel, request, handle)) {
          if (fingerprint && text.length <= 16 * 1024 * 1024) void storeNovelText(fingerprint, text)
          if (fingerprint && handle) void storeNovelHandle(fingerprint, handle)
          else if (expected && !revised) void storeNovelHandle(expected.fingerprint)
          if (expected) setDialog((current) => current?.kind === 'recentNovels' ? null : current)
        }
      }
      if (expected && fingerprint !== expected.fingerprint) {
        setRevisedNovel({ name: file.name, open: () => void open(true).catch(readFailed) })
      } else {
        await open(false)
      }
    } catch {
      readFailed()
    }
  }, [doc.pageLength, doc.nameSetId, saveReading, showText])

  const pickLocalNovel = useCallback((expected: RecentNovel | null = null) => {
    const browse = () => {
      fileToLocate.current = expected
      fileInputRef.current?.click()
    }
    try {
      const picker = pickTextFileHandle(textFileLabel)
      if (!picker) {
        browse()
        return
      }
      void picker.then(async ([handle]) => {
        if (handle) await openLocalNovel(await handle.getFile(), expected, handle)
      }).catch((error: unknown) => {
        if (error instanceof DOMException && error.name === 'AbortError') return
        browse()
      })
    } catch {
      browse()
    }
  }, [openLocalNovel, textFileLabel])

  const handleOpenFile = useCallback(() => pickLocalNovel(), [pickLocalNovel])

  function handleFileSelected(e: React.ChangeEvent<HTMLInputElement>) {
    const file = e.target.files?.[0]
    const expected = fileToLocate.current
    e.target.value = ''
    fileToLocate.current = null
    if (file) void openLocalNovel(file, expected)
  }

  function handleOpenRecentNovels() {
    saveReading()
    setRecentNovels(loadRecentNovels())
    setRecentProblem(null)
    setRecentHandles(null)
    setRevisedNovel(null)
    setDialog({ kind: 'recentNovels' })
    void loadNovelHandles().then(setRecentHandles)
  }

  async function openRecentNovel(novel: RecentNovel) {
    const handle = recentHandles?.get(novel.fingerprint)
    if (handle) {
      try {
        if (handle.requestPermission && await handle.requestPermission({ mode: 'read' }) !== 'granted') {
          setRecentProblem({ fingerprint: novel.fingerprint, message: 'Hanvi needs access to the file.' })
          return
        }
        await openLocalNovel(await handle.getFile(), novel, handle)
        return
      } catch {
        setRecentProblem({ fingerprint: novel.fingerprint, message: 'Hanvi could not reopen the file.' })
        return
      }
    }
    const cached = await loadNovelText(novel.fingerprint)
    if (cached !== undefined) {
      const request = ++openRequest.current
      saveReading()
      const latest = loadRecentNovels().find((item) => item.fingerprint === novel.fingerprint)
      if (latest && await showText(cached, latest.name, true, latest, request, undefined,
        Object.keys(latest.scroll).length ? undefined : latest.sourceOffset)) setDialog(null)
      return
    }
    setRecentProblem({ fingerprint: novel.fingerprint, message: 'Select the original file to resume reading.' })
  }

  async function* recentNovelsForDrive() {
    saveReading()
    const handles = await loadNovelHandles()
    const namesets = await core.nameSets()
    for (const recent of loadRecentNovels()) {
      let text = activeReading.current?.fingerprint === recent.fingerprint ? doc.text : await loadNovelText(recent.fingerprint)
      if (text === undefined) {
        const handle = handles.get(recent.fingerprint)
        try { if (handle) text = await core.normalize(await (await handle.getFile()).text()) } catch { continue }
      }
      if (!text || await fingerprintText(text) !== recent.fingerprint) continue
      let offset = recent.sourceOffset
      if (offset === undefined) {
        const pages = paginate(text, recent.pageLength)
        offset = pageStartOffset(pages, Math.min(recent.page, pages.length - 1))
      }
      yield { text, title: recent.name, offset,
        pageLength: recent.pageLength, nameset: namesets.find((set) => set.id === recent.nameSetId)?.title ?? '',
        overrides: recent.overrides, chapters: loadChapterMarkers(recent.fingerprint) }
    }
  }

  function openDriveSync(novels = false) {
    // Google may open a popup, so start renewal from the menu click.
    driveSyncRef.current?.restoreConnection()
    setDialog({ kind: 'drive', novels })
  }

  async function openDriveNovel(fingerprint: string, text: string, state: NovelReadingState) {
    const request = ++openRequest.current
    saveReading()
    const nameSetId = (await core.nameSets()).find((set) => set.title === state.nameset)?.id ?? -1
    if (request !== openRequest.current) return
    const previous = loadRecentNovels().find((novel) => novel.fingerprint === fingerprint)
    const fixes = new Map(state.overrides.map((fix) => [JSON.stringify([fix.offset, fix.cn]), fix]))
    for (const fix of previous?.overrides ?? []) fixes.set(JSON.stringify([fix.offset, fix.cn]), fix)
    mergeChapterMarkers(fingerprint, state.chapters)
    const novel: RecentNovel = { fingerprint, name: state.title, page: 0, pageLength: normalizePageLength(state.pageLength),
      nameSetId, sourceOffset: state.offset, scroll: {}, overrides: [...fixes.values()] }
    if (await showText(text, state.title, true, novel, request, undefined, state.offset)) {
      await storeNovelText(fingerprint, text)
      setDialog(null)
    }
  }

  // Reads the clipboard, or opens a paste box where the page may not (phones need a way to
  // paste that does not rely on Ctrl+V).
  const handleReadClipboard = useCallback(async (append = false) => {
    if (readingClipboard.current) return
    readingClipboard.current = true
    const request = openRequest.current
    try {
      const text = await readClipboard()
      if (request !== openRequest.current) return
      if (text === null) {
        setPasteMode(append ? 'append' : 'replace')
      } else if (!text.trim()) {
        setStatusMessage('Clipboard is empty.')
      } else {
        await loadText(text, '', append)
      }
    } finally {
      readingClipboard.current = false
    }
  }, [loadText])

  // Save converted text to file
  const handleSaveToFile = useCallback(async (append = false) => {
    if (savingFile.current) return
    if (!doc.text) {
      setStatusMessage('No text to save.')
      return
    }

    savingFile.current = true
    const fixes = overrides.current
    let started = false
    try {
      let target: FileSystemFileHandle | undefined
      if (append) {
        const picker = pickTextFileHandle(textFileLabel)
        if (!picker) {
          setStatusMessage('This browser cannot append to a local file.')
          return
        }
        const [handle] = await picker
        if (!handle) return
        await checkAppendTarget(handle)
        if (handle.requestPermission && await handle.requestPermission({ mode: 'readwrite' }) !== 'granted') {
          setStatusMessage('Hanvi needs permission to write to the file.')
          return
        }
        target = handle
      }

      started = true
      setIsBusy(true)
      setStatusMessage('Converting full document to plain text…')
      setProgressPercent(50)

      const plainVn = await core.convertPlain(doc.text, fixes)
      if (target) {
        await appendText(target, plainVn)
        setStatusMessage(message('Translation appended to “{0}”.', target.name))
      } else {
        download(await suggestSaveFileName(doc.title, doc.fromFile), plainVn)
        setStatusMessage('Saved to file.')
      }

      setProgressPercent(100)
    } catch (err) {
      if (!started && err instanceof DOMException && err.name === 'AbortError') return
      setStatusMessage(message('Failed to save: {0}', errorMessage(err)))
    } finally {
      savingFile.current = false
      if (started) setIsBusy(false)
    }
  }, [doc.text, doc.title, doc.fromFile, textFileLabel])

  // Copy Vietnamese text
  const handleCopyVietnamese = useCallback(() => {
    if (!doc.document || doc.document.length === 0) {
      setStatusMessage('No converted text to copy.')
      return
    }

    const lines = doc.document.map((para) => {
      let line = ''
      for (const tok of para) {
        if (tok.vnSpace) line += ' '
        line += tok.vn
      }
      return line
    })

    void writeClipboard(lines.join('\n')).then((copied) =>
      setStatusMessage(copied ? 'Vietnamese text copied to clipboard.' : 'Could not copy to the clipboard.'),
    )
  }, [doc.document])

  // Re-convert current page
  const handleReconvert = useCallback(async () => {
    await convertPage(doc.pages, doc.currentPage)
  }, [doc.pages, doc.currentPage, convertPage])

  // After the dictionary changed (here or in another tab): refresh namesets, follow the core if
  // it dropped a deleted active nameset, and re-convert the page.
  const handleDictionaryChanged = useCallback(async () => {
    const [sets, active, available] = await Promise.all([
      core.nameSets(),
      core.activeNameSet(),
      core.frequencySegmentationAvailable(),
    ])
    setNameSets(sets)
    setDoc((d) => ({ ...d, nameSetId: active }))
    if (activeReading.current && activeReading.current.nameSetId !== active) {
      activeReading.current.nameSetId = active
      saveReading()
    }
    setSegmentationAvailable(available)
    await handleReconvert()
  }, [handleReconvert, saveReading])

  const handleSetSegmentation = useCallback(
    async (enabled: boolean) => {
      if (enabled === frequencySegmentation) return
      setFrequencySegmentation(enabled)
      saveFrequencySegmentation(enabled)
      await core.setFrequencySegmentation(enabled)
      await handleReconvert()
    },
    [frequencySegmentation, handleReconvert],
  )

  // Reload dictionaries
  const handleReloadDict = useCallback(async () => {
    setIsBusy(true)
    setStatusMessage('Reloading dictionary…')
    try {
      await core.reloadDict()
      await handleDictionaryChanged()
      setStatusMessage('Dictionary reloaded.')
    } catch (err) {
      setStatusMessage(message('Reload error: {0}', errorMessage(err)))
    } finally {
      setIsBusy(false)
    }
  }, [handleDictionaryChanged])

  function dialogClosed(changed: boolean) {
    setDialog(null)
    if (!changed) return
    void requestPersistence()
    void handleDictionaryChanged()
  }

  // The menu says where the dictionary is kept; it may have changed since it last opened.
  useEffect(() => {
    if (isMenuOpen && coreStatus.state === 'ready') void describeStorage().then(setStorageNote)
  }, [isMenuOpen, coreStatus.state])

  // Downloads the whole dictionary as a dict.db the desktop app can open.
  const handleExportDict = useCallback(async () => {
    setIsBusy(true)
    setStatusMessage('Exporting the dictionary…')
    try {
      download('dict.db', await core.exportDb())
      setStatusMessage('Dictionary exported as dict.db.')
    } catch (err) {
      setStatusMessage(message('Export failed: {0}', errorMessage(err)))
    } finally {
      setIsBusy(false)
    }
  }, [])

  function handleDbFileSelected(e: React.ChangeEvent<HTMLInputElement>) {
    const file = e.target.files?.[0]
    e.target.value = ''
    if (file) setDialog({ kind: 'import', file })
  }

  // The page is re-converted even after a failure, which may come after the swap (when storing
  // it); the outcome is shown last, as re-converting reports its own status.
  async function replaceDictionary(working: Message, done: Message, replace: () => Promise<void>) {
    setIsBusy(true)
    setStatusMessage(working)
    let outcome = done
    try {
      await replace()
    } catch (err) {
      outcome = errorMessage(err)
    }
    await handleDictionaryChanged()
    setIsBusy(false)
    setStatusMessage(outcome)
  }

  function handleImportDict(file: File) {
    void replaceDictionary(message('Importing {0}…', file.name), message('Imported {0}.', file.name), async () => {
      const bytes = new Uint8Array(await file.arrayBuffer())
      await core.importDb(Comlink.transfer(bytes, [bytes.buffer]))
      void requestPersistence()
    })
  }

  function handleResetDict() {
    void replaceDictionary('Restoring the bundled dictionary…', 'Restored the bundled dictionary.', () =>
      core.resetDb(),
    )
  }

  const handleEditRequest = useCallback((target: EditTarget) => {
    if (target.kind === 'rule') {
      setDialog({ kind: 'rule', rule: target.rule })
      return
    }
    const picks = new Map<number, string>()
    for (const token of target.tokens ?? []) {
      const override = overrides.current.find((o) => o.offset === token.offset && o.cn === token.cn)
      if (override) picks.set(token.id, override.vn)
    }
    setDialog({ kind: 'dict', text: target.text, tokens: target.tokens, picks })
  }, [])

  // Picks a translation for one occurrence of a word, or (null) goes back to the dictionary's. The
  // popup reports a change when it closes, which re-converts the page.
  const handleOverride = useCallback((token: Token, vn: string | null) => {
    const rest = overrides.current.filter((o) => o.offset !== token.offset || (vn === null && o.cn !== token.cn))
    overrides.current = vn === null ? rest : [...rest, { offset: token.offset, cn: token.cn, vn }]
    saveReading()
  }, [saveReading])

  // Touch screens have no right-click (iOS fires no contextmenu at all), so tapping inside the
  // selection edits it. A ref keeps the callbacks below, and so the panes, from changing on
  // every click.
  const selectionRef = useRef<TokenSelection | null>(null)
  useEffect(() => {
    selectionRef.current = selection
  }, [selection])

  // Edits the selected tokens; false when there is nothing to edit.
  const editSelection = useCallback(() => {
    const cur = selectionRef.current
    if (!cur) return false
    const target: EditTarget | null = cur.startOffset !== undefined || cur.endOffset !== undefined
      ? { kind: 'text', text: selectedChinese(flatTokens, cur) }
      : editTargetOfTokens(flatTokens.slice(cur.startIndex, cur.endIndex + 1).map((ft) => ft.token))
    if (target) handleEditRequest(target)
    return target !== null
  }, [flatTokens, handleEditRequest])

  const handleClickToken = useCallback(
    (
      token: Token | null,
      viaTouch: boolean,
      pIdx?: number,
      tIdx?: number,
      role: Role = 'vn',
    ) => {
      if (!token || pIdx === undefined || tIdx === undefined) {
        setActiveTokenId(null)
        setSelection(null)
        return
      }

      const flatIndex = flatTokens.findIndex((ft) => ft.pIdx === pIdx && ft.tIdx === tIdx)
      if (flatIndex === -1) {
        setActiveTokenId(token.id)
        setSelection(null)
        return
      }

      const curSel = selectionRef.current
      if (viaTouch && curSel && flatIndex >= curSel.startIndex && flatIndex <= curSel.endIndex) {
        editSelection()
        return
      }

      setActiveTokenId(token.id)
      setSelection({
        startIndex: flatIndex,
        endIndex: flatIndex,
        anchorIndex: flatIndex,
        activeRole: role,
      })

      // Only phones get the toolbar; other touch screens (a touch laptop) edit with a second tap.
      if (isMobile) setStatusMessage('Tap ◀ / ▶ to add one character, or tap the word to edit.')
      else if (viaTouch) setStatusMessage('Tap the highlighted word again to edit it.')
    },
    [flatTokens, editSelection, isMobile],
  )

  // Keep the original word as the toolbar anchor while the selection grows.
  const handleExpand = useCallback(
    (step: -1 | 1) => {
      const cur = selectionRef.current
      if (!cur) return
      const next = expandSelection(flatTokens, cur, step)
      if (!next) return
      // Set here too, so a second tap before the next render grows it again.
      selectionRef.current = next
      setSelection(next)
      setStatusMessage(message('Selected {0} characters. Tap Edit to edit.', Array.from(selectedChinese(flatTokens, next)).length))
    },
    [flatTokens],
  )

  const handleClearSelection = useCallback(() => {
    setSelection(null)
    setActiveTokenId(null)
  }, [])

  // Page navigation
  const handlePageChange = useCallback(
    async (newPage: number) => {
      if (newPage < 0 || newPage >= doc.pages.length) return
      setActiveTokenId(null) // token ids restart on every page
      await convertPage(doc.pages, newPage)
    },
    [doc.pages, convertPage],
  )

  async function jumpToSource(offset: number, select = false) {
    if (offset < 0 || offset >= doc.text.length) return
    const page = pageContainingOffset(doc.pages, offset)
    const rendered = page === doc.currentPage && !isBusy ? doc.document : null
    setActiveTokenId(null)
    setSelection(null)
    setDoc((current) => ({
      ...current, currentPage: page, initialScroll: {}, initialSourceOffset: offset, document: rendered,
    }))
    const paragraphs = rendered ?? await convertPage(doc.pages, page)
    if (select && paragraphs) {
      for (const paragraph of paragraphs) {
        const token = paragraph.find((tok) => tok.offset <= offset && tok.offset + tok.cn.length > offset)
        if (token) {
          setActiveTokenId(token.id)
          break
        }
      }
    }
  }

  function removeNovelFix(fix: TokenOverride) {
    overrides.current = overrides.current.filter((entry) => entry !== fix)
    saveReading()
    setDialog({ kind: 'novelFixes', fixes: overrides.current })
    void handleReconvert()
  }

  function openContents() {
    const fingerprint = activeReading.current?.fingerprint
    const chapters = fingerprint ? loadChapterMarkers(fingerprint) : doc.chapters
    if (fingerprint) setDoc((current) => ({ ...current, chapters }))
    setContentsOpen(true)
    return chapters
  }

  function toggleContents() {
    if (contentsOpen) setContentsOpen(false)
    else if (doc.pages.length > 0) openContents()
  }

  function updateChapter(offset: number, title: string | null): boolean {
    const fingerprint = activeReading.current?.fingerprint
    try {
      const chapters = editChapterMarker(doc.chapters, offset, title, fingerprint)
      setDoc((current) => ({ ...current, chapters }))
      return true
    } catch {
      return false
    }
  }

  // Chars per page change
  async function handleCharPerPageChange(newChars: number) {
    const pages = paginate(doc.text, newChars)
    const oldPageStart = pageStartOffset(doc.pages, doc.currentPage)
    const offset = (doc.document ? workspaceRef.current?.topParagraphOffset() : doc.initialSourceOffset)
      ?? oldPageStart
    const page = pageContainingOffset(pages, offset)
    // The existing layout is usable when the new page covers the same slice of source text.
    if (!isBusy && doc.document && pages[page] === doc.pages[doc.currentPage] && pageStartOffset(pages, page) === oldPageStart) {
      const scroll = workspaceRef.current?.readScroll() ?? {}
      setDoc((d) => ({
        ...d, pageLength: newChars, pages, currentPage: page, initialScroll: scroll, initialSourceOffset: undefined,
      }))
      return
    }
    setActiveTokenId(null)
    setDoc((d) => ({
      ...d, pageLength: newChars, pages, currentPage: page, initialScroll: {},
      initialSourceOffset: offset, document: null,
    }))
    await convertPage(pages, page)
  }

  // Nameset selection
  async function handleSelectNameset(id: number) {
    await core.loadNameSet(id)
    setDoc((d) => ({ ...d, nameSetId: id }))
    if (activeReading.current) {
      activeReading.current.nameSetId = id
      saveReading()
    }
    await handleReconvert()
  }

  const activeNameset = nameSets.find((s) => s.id === doc.nameSetId) ?? null
  const activeNamesetTitle = activeNameset?.title ?? ''

  function openActiveNamesetEntries() {
    if (activeNameset) setDialog({ kind: 'entries', source: { kind: 'nameset', nameSet: activeNameset } })
    else setStatusMessage('No nameset is active. Choose one first.')
  }

  // Tokens of the page by id, in reading order, for keyboard navigation. A grammar rule's start
  // and end tokens share one id.
  const tokensById = useMemo(() => {
    const byId = new Map<number, Token>()
    for (const paragraph of doc.document ?? []) {
      for (const token of paragraph) if (!byId.has(token.id)) byId.set(token.id, token)
    }
    return byId
  }, [doc.document])
  const tokenIds = useMemo(() => [...tokensById.keys()], [tokensById])

  // Ref holding actions for global shortcut listener
  const actionsRef = useRef({
    loadText,
    handleOpenFile,
    handleReadClipboard,
    handleSaveToFile,
    handleCopyVietnamese,
    handleReconvert,
    handlePageChange,
    handleDictionaryChanged,
    handleEditRequest,
    toggleContents,
    doc,
    activeTokenId,
    tokensById,
    tokenIds,
    flatTokens,
    editSelection,
  })

  useEffect(() => {
    actionsRef.current = {
      loadText,
      handleOpenFile,
      handleReadClipboard,
      handleSaveToFile,
      handleCopyVietnamese,
      handleReconvert,
      handlePageChange,
      handleDictionaryChanged,
      handleEditRequest,
      toggleContents,
      doc,
      activeTokenId,
      tokensById,
      tokenIds,
      flatTokens,
      editSelection,
    }
  })

  // Another tab saved dictionary edits; the worker has loaded them.
  useEffect(() => {
    void core.onExternalChange(
      Comlink.proxy(async () => {
        await actionsRef.current.handleDictionaryChanged()
        setStatusMessage('Dictionary updated from another tab.')
      }),
    )
    void core.onSaveError(
      Comlink.proxy((detail: string) => setStatusMessage(message('Could not save the dictionary: {0}', errorMessage(detail)))),
    )
  }, [])

  // Global Keyboard Shortcuts
  useEffect(() => {
    function handleKeyDown(e: KeyboardEvent) {
      const activeEl = document.activeElement
      const isInput =
        activeEl instanceof HTMLInputElement || activeEl instanceof HTMLTextAreaElement
      // Dialogs handle their own keys.
      if (document.querySelector('.modal-backdrop')) return

      const {
        handleOpenFile: openFile,
        handleReadClipboard: paste,
        handleSaveToFile: saveFile,
        handleCopyVietnamese: copyVn,
        handleReconvert: reconvert,
        handlePageChange: pageChange,
        handleEditRequest: editRequest,
        toggleContents: contents,
        doc: curDoc,
        activeTokenId: activeId,
        tokensById: byId,
        tokenIds: ids,
        flatTokens: flat,
        editSelection: editSelected,
      } = actionsRef.current

      const contentsModifiers = (e.ctrlKey && !e.altKey && !e.shiftKey) || (e.altKey && e.shiftKey && !e.ctrlKey)
      if (contentsModifiers && !e.metaKey && e.key.toLowerCase() === 'l') {
        e.preventDefault()
        if (!e.repeat) contents()
        return
      }

      // Ctrl + O: Open File
      if (e.ctrlKey && e.key.toLowerCase() === 'o') {
        e.preventDefault()
        openFile()
        return
      }

      // Ctrl+S saves a new file. Ctrl+Shift+S appends to an existing file.
      if (e.ctrlKey && !e.altKey && !e.metaKey && e.key.toLowerCase() === 's') {
        e.preventDefault()
        void saveFile(e.shiftKey)
        return
      }

      if (!isInput && e.ctrlKey && e.shiftKey && !e.altKey && !e.metaKey && e.key.toLowerCase() === 'v') {
        e.preventDefault()
        if (!e.repeat) void paste(true)
        return
      }

      // Ctrl + Shift + C: Copy Vietnamese
      if (e.ctrlKey && e.shiftKey && e.key.toLowerCase() === 'c') {
        e.preventDefault()
        copyVn()
        return
      }

      // Ctrl + D / Ctrl + Shift + D: phrase / global name lists
      if (e.ctrlKey && e.key.toLowerCase() === 'd') {
        e.preventDefault()
        setDialog({ kind: 'entries', source: { kind: e.shiftKey ? 'names' : 'phrases' } })
        return
      }

      // Ctrl + H: recent dictionary changes
      if (e.ctrlKey && !e.shiftKey && e.key.toLowerCase() === 'h') {
        e.preventDefault()
        setDialog({ kind: 'history' })
        return
      }

      // Ctrl + R: Re-convert
      if (e.ctrlKey && !e.shiftKey && e.key.toLowerCase() === 'r') {
        e.preventDefault()
        void reconvert()
        return
      }

      if (isInput || e.ctrlKey || e.altKey || e.metaKey) return

      // With a token highlighted, as on the desktop: Left/Right move to the previous/next token
      // (the panes scroll to it), Enter/Space/E edit it, Escape clears the highlight.
      if (activeId !== null && byId.has(activeId)) {
        const index = ids.indexOf(activeId)
        if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') {
          e.preventDefault()
          const next = ids[index + (e.key === 'ArrowLeft' ? -1 : 1)]
          if (next !== undefined) {
            setActiveTokenId(next)
            const nextIdx = flat.findIndex((ft) => ft.token.id === next)
            setSelection(
              nextIdx === -1
                ? null
                : { startIndex: nextIdx, endIndex: nextIdx, anchorIndex: nextIdx, activeRole: 'vn' },
            )
          }
          return
        }
        if (e.key === 'Enter' || e.key === ' ' || e.key.toLowerCase() === 'e') {
          e.preventDefault()
          // A re-convert clears the selection but keeps the highlighted token.
          if (!editSelected()) {
            const target = editTargetOfTokens([byId.get(activeId)!])
            if (target) editRequest(target)
          }
          return
        }
        if (e.key === 'Escape') {
          setActiveTokenId(null)
          setSelection(null)
          return
        }
      }

      // Arrow Left/Right: Page navigation
      if (curDoc.pages.length > 1) {
        if (e.key === 'ArrowLeft' && curDoc.currentPage > 0) {
          e.preventDefault()
          void pageChange(curDoc.currentPage - 1)
        } else if (e.key === 'ArrowRight' && curDoc.currentPage < curDoc.pages.length - 1) {
          e.preventDefault()
          void pageChange(curDoc.currentPage + 1)
        }
      }
    }

    window.addEventListener('keydown', handleKeyDown)
    return () => window.removeEventListener('keydown', handleKeyDown)
  }, [])

  // Drags that start inside the page (e.g. a selection in a pane) must not replace the document.
  useEffect(() => {
    const onStart = () => (internalDrag.current = true)
    const onEnd = () => (internalDrag.current = false)
    window.addEventListener('dragstart', onStart)
    window.addEventListener('dragend', onEnd)
    return () => {
      window.removeEventListener('dragstart', onStart)
      window.removeEventListener('dragend', onEnd)
    }
  }, [])

  function droppedKind(e: React.DragEvent): 'file' | 'text' | null {
    if (dialog || pasteMode || internalDrag.current) return null
    const types = Array.from(e.dataTransfer.types)
    if (types.includes('Files')) return 'file'
    if (types.includes('text/plain')) return 'text'
    return null
  }

  function handleDragEnter(e: React.DragEvent) {
    const kind = droppedKind(e)
    if (!kind) return
    e.preventDefault()
    dragDepth.current += 1
    setDragKind(kind)
  }

  function handleDragOver(e: React.DragEvent) {
    const kind = droppedKind(e)
    if (!kind) return
    // Text dropped on a text field is inserted there by the browser, as usual.
    if (kind === 'text' && (e.target as HTMLElement | null)?.closest('input, textarea')) return
    e.preventDefault()
    e.dataTransfer.dropEffect = 'copy'
  }

  function handleDragLeave() {
    if (dragDepth.current === 0) return
    dragDepth.current -= 1
    if (dragDepth.current === 0) setDragKind(null)
  }

  async function handleDrop(e: React.DragEvent) {
    dragDepth.current = 0
    setDragKind(null)
    if (dialog || pasteMode || internalDrag.current) return

    const file = e.dataTransfer.files[0]
    if (file) {
      e.preventDefault()
      if (file.name.toLowerCase().endsWith('.db')) {
        setDialog({ kind: 'import', file })
        return
      }
      const item = Array.from(e.dataTransfer.items).find((item) => item.kind === 'file') as
        (DataTransferItem & { getAsFileSystemHandle?: () => Promise<FileSystemHandle | null> }) | undefined
      const handle = await item?.getAsFileSystemHandle?.().catch(() => null)
      await openLocalNovel(file, null, handle?.kind === 'file' ? handle as FileSystemFileHandle : undefined)
      return
    }

    const target = e.target as HTMLElement | null
    if (target?.closest('input, textarea, .modal-backdrop')) return
    const droppedText = e.dataTransfer.getData('text/plain')
    if (droppedText.trim()) {
      e.preventDefault()
      await loadText(droppedText, '')
    }
  }

  const content = (
    <div
      className="hanvi-app"
      onDragEnter={handleDragEnter}
      onDragOver={handleDragOver}
      onDragLeave={handleDragLeave}
      onDrop={(e) => void handleDrop(e)}
    >
      <input
        ref={fileInputRef}
        type="file"
        accept=".txt,text/plain"
        style={{ display: 'none' }}
        onChange={handleFileSelected}
      />
      {/* No accept filter: iOS greys out files whose type it does not know, and .db is one.
          The worker checks the file instead. */}
      <input ref={dbInputRef} type="file" style={{ display: 'none' }} onChange={handleDbFileSelected} />

      <Header
        isMenuOpen={isMenuOpen}
        contentsOpen={contentsOpen}
        canOpenContents={doc.pages.length > 0}
        onToggleContents={toggleContents}
        statusText={
          coreStatus.state === 'loading'
            ? t("Loading…")
            : coreStatus.state === 'error'
              ? t("Core Error")
              : t("Ready")
        }
        isBusy={isBusy}
        hasUpdate={needRefresh}
        onApplyUpdate={() => void updateServiceWorker(true)}
        onDismissUpdate={() => setNeedRefresh(false)}
        onToggleMenu={() => setIsMenuOpen((prev) => !prev)}
        onCloseMenu={() => setIsMenuOpen(false)}
        onOpenFile={handleOpenFile}
        onOpenRecentNovels={handleOpenRecentNovels}
        onReadClipboard={handleReadClipboard}
        onSaveToFile={handleSaveToFile}
        onCopyVietnamese={handleCopyVietnamese}
        onOpenNamesetChooser={() => setIsNamesetChooserOpen(true)}
        onOpenNamesetEntries={openActiveNamesetEntries}
        onOpenNamesetsManager={() => setDialog({ kind: 'namesets' })}
        onOpenPhrases={() => setDialog({ kind: 'entries', source: { kind: 'phrases' } })}
        onOpenNames={() => setDialog({ kind: 'entries', source: { kind: 'names' } })}
        onOpenHistory={() => setDialog({ kind: 'history' })}
        onOpenNovelFixes={() => setDialog({ kind: 'novelFixes', fixes: overrides.current })}
        onOpenAppearance={() => setDialog({ kind: 'appearance' })}
        onSelectLanguage={(language) => setAppearance((current) =>
          current.language === language ? current : { ...current, language })}
        onReconvert={handleReconvert}
        onReloadDict={handleReloadDict}
        onDriveSync={() => openDriveSync()}
        onExportDict={handleExportDict}
        onImportDict={() => dbInputRef.current?.click()}
        onResetDict={() => setDialog({ kind: 'reset' })}
        storageNote={storageNote ? t(storageNote) : ''}
      />

      <Workspace
        ref={workspaceRef}
        doc={doc}
        activeTokenId={activeTokenId}
        selectedTokenIds={selectedTokenIds}
        selection={dialog ? null : selection}
        flatTokens={flatTokens}
        isMobile={isMobile}
        frequencySegmentation={frequencySegmentation}
        segmentationAvailable={segmentationAvailable}
        onSetSegmentation={(enabled) => void handleSetSegmentation(enabled)}
        onExpand={handleExpand}
        onEditSelection={editSelection}
        onClearSelection={handleClearSelection}
        onClickToken={handleClickToken}
        onEditRequest={handleEditRequest}
        onPageChange={handlePageChange}
        contentsOpen={contentsOpen}
        onOpenContents={openContents}
        onCloseContents={() => setContentsOpen(false)}
        onEditChapter={updateChapter}
        onJumpToSource={jumpToSource}
        onReadingScroll={handleReadingScroll}
        onPagePositioned={handlePagePositioned}
        onCopyVietnamese={handleCopyVietnamese}
        onPaste={() => void handleReadClipboard()}
        onOpenFile={handleOpenFile}
      />

      <BottomBar
        progressPercent={progressPercent}
        statusMessage={t(statusMessage)}
        activeNamesetTitle={activeNamesetTitle}
        charPerPage={doc.pageLength}
        onOpenNamesetChooser={() => setIsNamesetChooserOpen(true)}
        onCharPerPageChange={handleCharPerPageChange}
      />

      <DriveSync
        ref={driveSyncRef}
        open={dialog?.kind === 'drive'}
        openNovels={dialog?.kind === 'drive' && !!dialog.novels}
        recentNovelsForDrive={recentNovelsForDrive}
        onOpenNovel={openDriveNovel}
        canApply={coreStatus.state === 'ready' && !isBusy && (!dialog || dialog.kind === 'drive')}
        onClose={() => setDialog(null)}
        onApplied={handleDictionaryChanged}
        onUpdateAvailable={setStatusMessage}
      />
      {dialog?.kind === 'dict' && (
        <DictPopup
          text={dialog.text}
          tokens={dialog.tokens}
          initialPicks={dialog.picks}
          canChooseCharacter={isMobile}
          activeNameSet={activeNameset}
          onOverride={handleOverride}
          onClose={dialogClosed}
        />
      )}
      {dialog?.kind === 'rule' && <RulePopup rule={dialog.rule} onClose={() => setDialog(null)} />}
      {dialog?.kind === 'entries' && (
        <EntriesEditor source={dialog.source} activeNameSet={activeNameset} onClose={dialogClosed} />
      )}
      {dialog?.kind === 'namesets' && <NamesetsManager activeNameSet={activeNameset} onClose={dialogClosed} />}
      {dialog?.kind === 'history' && <HistoryDialog nameSets={nameSets} onClose={dialogClosed} />}
      {dialog?.kind === 'novelFixes' && (
        <NovelFixesDialog text={doc.text} pages={doc.pages} fixes={dialog.fixes} onRemove={removeNovelFix}
          onClose={() => setDialog(null)} onJump={(offset) => {
            setDialog(null)
            void jumpToSource(offset, true)
          }} />
      )}
      {dialog?.kind === 'recentNovels' && (
        <RecentNovelsDialog
          novels={recentNovels}
          problem={recentProblem}
          isBusy={recentHandles === null || isBusy}
          onOpen={(novel) => void openRecentNovel(novel)}
          onLocate={pickLocalNovel}
          onDrive={() => openDriveSync(true)}
          onRemove={(fingerprint) => {
            removeRecentNovel(fingerprint)
            setRecentNovels(loadRecentNovels())
          }}
          onClose={() => {
            setRevisedNovel(null)
            setDialog(null)
          }}
        />
      )}
      {dialog?.kind === 'recentNovels' && revisedNovel && (
        <ConfirmDialog title={t('Open revised novel?')} confirmLabel={t('Open revised file')} danger={false}
          onConfirm={revisedNovel.open} onClose={() => setRevisedNovel(null)}>
          <p>{revisedNovel.name}</p>
          <p>{t('This file differs from the saved novel. The saved reading position and chapter markers may point to different passages.')}</p>
        </ConfirmDialog>
      )}
      {dialog?.kind === 'appearance' && (
        <AppearanceDialog
          settings={appearance}
          onChange={setAppearance}
          onClose={() => setDialog(null)}
        />
      )}
      {dialog?.kind === 'import' && (
        <ConfirmDialog
          title={t("Import dictionary")}
          confirmLabel={t("Replace")}
          extraAction={{ label: t("Export current first"), onClick: () => void handleExportDict() }}
          onConfirm={() => handleImportDict(dialog.file)}
          onClose={() => setDialog(null)}
        >
          <p>
            {t('Replace your dictionary with {0}? All of your current phrases, names and namesets, edits included, are replaced; other open tabs switch too.', dialog.file.name)}
          </p>
        </ConfirmDialog>
      )}
      {dialog?.kind === 'reset' && (
        <ConfirmDialog
          title={t("Reset dictionary")}
          confirmLabel={t("Reset")}
          extraAction={{ label: t("Export current first"), onClick: () => void handleExportDict() }}
          onConfirm={handleResetDict}
          onClose={() => setDialog(null)}
        >
          <p>
            {t("Go back to the dictionary that comes with Hanvi? Every edit and nameset you made, and any imported dictionary, is discarded.")}
          </p>
        </ConfirmDialog>
      )}

      {pasteMode && (
        <PasteDialog
          append={pasteMode === 'append'}
          onText={(text) => void loadText(text, '', pasteMode === 'append')}
          onClose={() => setPasteMode(null)}
        />
      )}

      <NamesetChooser
        isOpen={isNamesetChooserOpen}
        nameSets={nameSets}
        activeSetId={doc.nameSetId}
        onSelect={handleSelectNameset}
        onClose={() => setIsNamesetChooserOpen(false)}
      />

      {dragKind && (
        <div className="drop-overlay" aria-hidden="true">
          <div className="drop-overlay-card">
            {dragKind === 'file' ? (
              <>
                <span className="drop-overlay-title">{t("Drop file to open")}</span>
                <span className="drop-overlay-subtitle">{t("Supports .txt text files and .db dictionaries")}</span>
              </>
            ) : (
              <span className="drop-overlay-title">{t("Drop text to convert")}</span>
            )}
          </div>
        </div>
      )}
    </div>
  )
  return <LocaleContext value={locale}>{content}</LocaleContext>
}
