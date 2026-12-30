import { useLocale } from '../locale'
import { useCallback, useEffect, useImperativeHandle, useLayoutEffect, useMemo, useRef, useState, type ReactNode, type Ref } from 'react'
import type { ChapterMarker } from '../chapterMarkers'
import type { DocumentState, Paragraph, ReadingScroll, Token } from '../core/types'
import { SearchIcon } from '../icons/SvgIcons'
import { ContentsPanel } from './ContentsPanel'
import { FindBar } from './FindBar'
import { MobileSelectionToolbar } from './MobileSelectionToolbar'
import { findPageMatches, findSourceMatches, hasSpaceBefore } from './pageSearch'
import { PageControls } from './PageControls'
import { Splitter } from './Splitter'
import { TokenView } from './TokenView'
import type { EditTarget, Role } from './editTarget'
import type { FlatToken, TokenSelection } from '../mobile'

const NO_PARAGRAPHS: Paragraph[] = []
const PANE_ROLES = ['cn', 'sv', 'vn'] as const

function paneContent(workspace: HTMLElement | null, role: Role) {
  return workspace?.querySelector<HTMLElement>(`.pane-${role} .pane-content`)
}

function readingPaneContent(workspace: HTMLElement | null, role: Role) {
  const preferred = paneContent(workspace, role)
  return preferred?.clientHeight ? preferred : paneContent(workspace, 'vn')
}

function topVisibleParagraph(pane: HTMLElement | null | undefined) {
  if (!pane?.clientHeight) return
  const top = pane.getBoundingClientRect().top + pane.clientTop
  for (const paragraph of pane.querySelectorAll<HTMLElement>('[data-source-offset]')) {
    const box = paragraph.getBoundingClientRect()
    if (box.height > 0 && box.bottom > top) return paragraph
  }
}

function chapterAnchor(paragraph: HTMLElement | null | undefined, selectedTitle?: string): ChapterMarker | undefined {
  if (!paragraph) return
  const title = (selectedTitle || paragraph.textContent || '').trim().slice(0, 120)
  return title ? { offset: Number(paragraph.dataset.sourceOffset), title } : undefined
}

// Pane proportions. The desktop splits extra width 1:4 on top of each side's preferred size,
// which leaves the left column at about 30% of a typical window; Chinese and Hán Việt share it evenly.
const DEFAULT_LAYOUT = { left: 0.3, top: 0.5 }
const LAYOUT_KEY = 'hanvi.layout'
// Smallest pane size, in pixels, the dividers can be dragged to.
const MIN_COLUMN = 200
const MIN_ROW = 100

type Layout = typeof DEFAULT_LAYOUT

// The divider positions are a per-browser convenience: storage may be unavailable, and then
// the defaults are used.
function loadLayout(): Layout {
  try {
    const stored = JSON.parse(localStorage.getItem(LAYOUT_KEY) ?? 'null')
    if (typeof stored?.left === 'number' && typeof stored?.top === 'number') return stored
  } catch {
    // ignore
  }
  return DEFAULT_LAYOUT
}

function saveLayout(layout: Layout) {
  try {
    localStorage.setItem(LAYOUT_KEY, JSON.stringify(layout))
  } catch {
    // ignore
  }
}

export interface WorkspaceHandle {
  topParagraphOffset: () => number | undefined
  readScroll: () => ReadingScroll
}

interface WorkspaceProps {
  ref: Ref<WorkspaceHandle>
  doc: DocumentState
  activeTokenId: number | null
  selectedTokenIds: number[]
  selection: TokenSelection | null
  flatTokens: FlatToken[]
  isMobile: boolean
  frequencySegmentation: boolean
  segmentationAvailable: boolean
  onSetSegmentation: (enabled: boolean) => void
  onExpand: (step: -1 | 1) => void
  onEditSelection: () => void
  onClearSelection: () => void
  onClickToken: (
    token: Token | null,
    viaTouch: boolean,
    pIdx?: number,
    tIdx?: number,
    role?: Role,
  ) => void
  onEditRequest: (target: EditTarget) => void
  onPageChange: (page: number) => void
  contentsOpen: boolean
  onOpenContents: () => ChapterMarker[]
  onCloseContents: () => void
  onEditChapter: (offset: number, title: string | null) => boolean
  onJumpToSource: (offset: number) => void
  onReadingScroll: (role: Role, top: number) => void
  onPagePositioned: (page: number, pageLength: number, scroll: ReadingScroll) => void
  onCopyVietnamese: () => void
  onPaste: () => void
  onOpenFile: () => void
}

export function Workspace({
  ref,
  doc,
  activeTokenId,
  selectedTokenIds,
  selection,
  flatTokens,
  isMobile,
  frequencySegmentation,
  segmentationAvailable,
  onSetSegmentation,
  onExpand,
  onEditSelection,
  onClearSelection,
  onClickToken,
  onEditRequest,
  onPageChange,
  contentsOpen,
  onOpenContents,
  onCloseContents,
  onEditChapter,
  onJumpToSource,
  onReadingScroll,
  onPagePositioned,
  onCopyVietnamese,
  onPaste,
  onOpenFile,
}: WorkspaceProps) {
  const { t } = useLocale()
  const [findRole, setFindRole] = useState<Role | null>(null)
  const [searchQueries, setSearchQueries] = useState<Partial<Record<Role, string>>>({})
  const [currentMatchIndex, setCurrentMatchIndex] = useState(0)
  const [searchAllPages, setSearchAllPages] = useState(false)
  const [sourceSelection, setSourceSelection] = useState<{ matches: number[]; index: number } | null>(null)
  const [hoveredTokenId, setHoveredTokenId] = useState<number | null>(null)
  const [layout, setLayout] = useState(loadLayout)

  function resize(change: Partial<Layout>) {
    setLayout((current) => {
      const updated = { ...current, ...change }
      saveLayout(updated)
      return updated
    })
  }

  const rawDocs = doc.document

  const searchQuery = findRole ? searchQueries[findRole] ?? '' : ''
  const inSource = findRole === 'cn' && searchAllPages
  const sourceMatches = useMemo(() => inSource ? findSourceMatches(doc.text, searchQuery) : [],
    [inSource, doc.text, searchQuery])
  const sourceIndex = sourceSelection?.matches === sourceMatches ? sourceSelection.index : -1
  const matches = useMemo(
    () => rawDocs && findRole && !inSource ? findPageMatches(rawDocs, findRole, searchQuery) : [],
    [rawDocs, findRole, inSource, searchQuery],
  )
  const matchIndex = matches.length ? currentMatchIndex % matches.length : 0
  const searchHighlights = useMemo(() => {
    const highlights = new Map<Token, boolean>()
    if (inSource && rawDocs && sourceIndex >= 0) {
      const start = sourceMatches[sourceIndex]
      const end = start + searchQuery.trim().length
      for (const paragraph of rawDocs) {
        for (const token of paragraph) {
          if (token.offset < end && token.offset + token.cn.length > start) highlights.set(token, true)
        }
      }
    }
    for (const [index, tokens] of matches.entries()) {
      for (const token of tokens) highlights.set(token, index === matchIndex || highlights.get(token) === true)
    }
    return highlights
  }, [matches, matchIndex, inSource, rawDocs, sourceIndex, sourceMatches, searchQuery])

  function stepMatch(direction: number) {
    if (inSource) {
      const count = sourceMatches.length
      if (!count) return
      const index = sourceIndex === -1 ? (direction > 0 ? 0 : count - 1) : (sourceIndex + direction + count) % count
      setSourceSelection({ matches: sourceMatches, index })
      onJumpToSource(sourceMatches[index])
    } else if (matches.length) {
      setCurrentMatchIndex((matchIndex + direction + matches.length) % matches.length)
    }
  }

  const workspaceRef = useRef<HTMLElement>(null)
  const readingRole = useRef<Role>('vn')
  useImperativeHandle(ref, () => ({
    topParagraphOffset() {
      const paragraph = topVisibleParagraph(readingPaneContent(workspaceRef.current, readingRole.current))
      if (paragraph) return Number(paragraph.dataset.sourceOffset)
    },
    readScroll() {
      const scroll: ReadingScroll = {}
      for (const role of PANE_ROLES) scroll[role] = paneContent(workspaceRef.current, role)?.scrollTop ?? 0
      return scroll
    },
  }), [])

  function currentChapterAnchor(): ChapterMarker | undefined {
    const workspace = workspaceRef.current
    if (!workspace || !doc.document) return

    const browserSelection = window.getSelection()
    if (browserSelection && !browserSelection.isCollapsed && browserSelection.rangeCount) {
      const range = browserSelection.getRangeAt(0)
      const ancestor = range.commonAncestorContainer
      const element = ancestor instanceof Element ? ancestor : ancestor.parentElement
      const canvas = element?.closest('.token-canvas')
      if (canvas && workspace.contains(canvas)) {
        for (const paragraph of canvas.querySelectorAll<HTMLElement>('[data-source-offset]')) {
          if (!range.intersectsNode(paragraph)) continue
          const selected = document.createRange()
          selected.selectNodeContents(paragraph)
          if (range.compareBoundaryPoints(Range.START_TO_START, selected) > 0) {
            selected.setStart(range.startContainer, range.startOffset)
          }
          if (range.compareBoundaryPoints(Range.END_TO_END, selected) < 0) {
            selected.setEnd(range.endContainer, range.endOffset)
          }
          const title = selected.toString().trim()
          if (title) return chapterAnchor(paragraph, title)
        }
      }
    }

    if (selection && flatTokens[selection.anchorIndex]?.token.id === activeTokenId) {
      const first = flatTokens[selection.startIndex]
      if (first) {
        const role = selection.activeRole
        const paragraph = paneContent(workspace, role)?.querySelector<HTMLElement>(`[data-p="${first.pIdx}"][data-source-offset]`)
        const title = selection.startIndex === selection.endIndex ? undefined : flatTokens
          .slice(selection.startIndex, selection.endIndex + 1)
          .filter(({ pIdx }) => pIdx === first.pIdx)
          .map(({ token }) => (hasSpaceBefore(token, role) ? ' ' : '') + token[role])
          .join('').trim()
        const anchor = chapterAnchor(paragraph, title)
        if (anchor) return anchor
      }
    }

    return chapterAnchor(topVisibleParagraph(readingPaneContent(workspace, readingRole.current)))
  }

  const openFind = useCallback((role: Role) => {
    if (findRole === role) {
      const input = workspaceRef.current?.querySelector<HTMLInputElement>(`.pane-${role} .findbar input`)
      input?.focus({ preventScroll: true })
      input?.select()
      return
    }
    setCurrentMatchIndex(0)
    setSourceSelection(null)
    setFindRole(role)
  }, [findRole])

  const closeFind = useCallback(() => {
    if (findRole) {
      workspaceRef.current?.querySelector<HTMLElement>(`.pane-${findRole} .pane-content`)
        ?.focus({ preventScroll: true })
      setFindRole(null)
      setSourceSelection(null)
    }
  }, [findRole])

  useEffect(() => {
    function handleFindShortcut(e: KeyboardEvent) {
      if (document.querySelector('.modal-backdrop')) return
      if (e.ctrlKey && !e.altKey && !e.shiftKey && e.key.toLowerCase() === 'f') {
        const focused = document.activeElement
        const role = PANE_ROLES.find((role) => {
          const pane = workspaceRef.current?.querySelector(`.pane-${role}`)
          return pane?.contains(focused) && pane.getClientRects().length > 0
        })
        e.preventDefault()
        openFind(role ?? 'vn')
      } else if (findRole && e.key === 'Escape') {
        e.preventDefault()
        e.stopPropagation()
        closeFind()
      }
    }
    window.addEventListener('keydown', handleFindShortcut, true)
    return () => window.removeEventListener('keydown', handleFindShortcut, true)
  }, [findRole, openFind, closeFind])

  const pageReady = rawDocs !== null
  // Measure the new scroll positions after the page renders so history can store them together.
  useLayoutEffect(() => {
    if (!pageReady) return
    const scroll: ReadingScroll = {}
    const offset = doc.initialSourceOffset
    for (const role of PANE_ROLES) {
      const pane = paneContent(workspaceRef.current, role)
      if (!pane) continue
      const paragraph = offset === undefined ? undefined :
        Array.from(pane.querySelectorAll<HTMLElement>('[data-source-end]')).find((p) => Number(p.dataset.sourceEnd) > offset)
      let top = doc.initialScroll[role] ?? 0
      if (paragraph && paragraph.dataset.p !== '0') {
        top = pane.scrollTop + paragraph.getBoundingClientRect().top - pane.getBoundingClientRect().top - pane.clientTop
      }
      pane.scrollTo(0, top)
      scroll[role] = pane.scrollTop
    }
    onPagePositioned(doc.currentPage, doc.pageLength, scroll)
  }, [doc.currentPage, doc.pages, doc.pageLength, doc.initialScroll, doc.initialSourceOffset, onPagePositioned, pageReady])

  // The highlighted token (clicked, or moved to with the arrow keys) is kept in view in every
  // pane: a pane where it is not comfortably visible scrolls to centre it.
  useEffect(() => {
    if (activeTokenId === null) return
    workspaceRef.current?.querySelectorAll<HTMLElement>('.pane-content').forEach((pane) => {
      const token = pane.querySelector(`.token[data-tid="${activeTokenId}"]`)
      // Hidden panes (on narrow screens only the Vietnamese one shows) have nothing to scroll.
      if (!token || pane.offsetParent === null) return
      const view = pane.getBoundingClientRect()
      const box = token.getBoundingClientRect()
      const margin = box.height
      if (box.top < view.top + margin || box.bottom > view.bottom - margin) {
        token.scrollIntoView({ block: 'center' })
      }
    })
  }, [activeTokenId])

  const searchPage = useRef<{ pages: string[]; paragraphs: Paragraph[] | null; offset?: number } | null>(null)
  useEffect(() => {
    if (!pageReady) return
    const repaginated = searchPage.current?.pages !== doc.pages &&
      (doc.initialSourceOffset !== undefined || searchPage.current?.paragraphs === rawDocs)
    const positioned = doc.initialSourceOffset !== undefined && searchPage.current?.offset !== doc.initialSourceOffset
    searchPage.current = { pages: doc.pages, paragraphs: rawDocs, offset: doc.initialSourceOffset }
    if (!findRole) return
    if (inSource) {
      if (sourceIndex < 0 || doc.initialSourceOffset !== sourceMatches[sourceIndex]) return
    } else if (repaginated || positioned || !matches.length) return
    for (const role of PANE_ROLES) {
      const pane = paneContent(workspaceRef.current, role)
      if (pane?.clientHeight) {
        pane.querySelector('.search-match-active')?.scrollIntoView({ block: 'nearest', inline: 'nearest' })
      }
    }
  }, [doc.initialSourceOffset, doc.pages, findRole, inSource, sourceIndex, sourceMatches, matches, matchIndex, pageReady, rawDocs])

  const paragraphs = rawDocs ?? NO_PARAGRAPHS

  // Highlights the hovered and selected tokens in every pane. Only this rule changes on hover:
  // the panes keep their DOM, and no font metrics change, so text never shifts.
  const allSelectedIds =
    selectedTokenIds.length > 0 ? selectedTokenIds : activeTokenId !== null ? [activeTokenId] : []

  const highlighted = [
    ...(hoveredTokenId !== null ? [hoveredTokenId] : []),
    ...allSelectedIds,
  ].map((id) => `.token-canvas .token[data-tid="${id}"]:not(.search-match)`)
  const highlightCss = highlighted.length
    ? `${highlighted.join(', ')} { color: var(--accent-hover-token); background-color: var(--highlight-token-bg); }`
    : ''

  function findButton(role: Role) {
    return (
      <button
        type="button"
        className="btn-icon-label"
        onClick={() => findRole === role ? closeFind() : openFind(role)}
        title={t("Find in page (Ctrl+F)")}
        aria-expanded={findRole === role}
      >
        <SearchIcon />
        <span>{t("Find")}</span>
      </button>
    )
  }

  function readingPane(role: Role, empty?: ReactNode) {
    return (
      <div
        className="pane-reading"
        onFocus={() => { readingRole.current = role }}
        onPointerDown={() => { readingRole.current = role }}
        onWheel={() => { readingRole.current = role }}
      >
        <div className="pane-content" tabIndex={0} onScroll={(e) => onReadingScroll(role, e.currentTarget.scrollTop)}>
          <TokenView
            paragraphs={paragraphs}
            role={role}
            empty={empty}
            searchHighlights={searchHighlights}
            onHoverToken={setHoveredTokenId}
            onClickToken={onClickToken}
            onEditRequest={onEditRequest}
          />
        </div>
        {findRole === role && (
          <FindBar
            searchQuery={searchQuery}
            onSearchChange={(query) => {
              setSearchQueries((previous) => ({ ...previous, [role]: query }))
              setCurrentMatchIndex(0)
              setSourceSelection(null)
            }}
            allPages={role === 'cn' && searchAllPages}
            onAllPagesChange={role === 'cn' ? (enabled) => {
              setSearchAllPages(enabled)
              setCurrentMatchIndex(0)
              setSourceSelection(null)
            } : undefined}
            matchCount={inSource ? sourceMatches.length : matches.length}
            currentMatchIndex={inSource ? sourceIndex : matchIndex}
            onNext={() => stepMatch(1)}
            onPrevious={() => stepMatch(-1)}
            onClose={closeFind}
          />
        )}
      </div>
    )
  }

  return (
    <main className="workspace-splitter" ref={workspaceRef}>
      <style>{highlightCss}</style>
      {/* Left Column: Chinese (top) & Sino-Vietnamese (bottom) */}
      <section className="column-left" style={{ flexBasis: `calc((100% - 6px) * ${layout.left})` }}>
        {/* Top Pane: Chinese */}
        <div className="pane-container pane-cn" style={{ flexBasis: `calc((100% - 6px) * ${layout.top})` }}>
          <div className="pane-header">
            <span className="pane-title">{t("Chinese Source")}</span>
            {findButton('cn')}
          </div>

          {readingPane('cn')}
        </div>

        <Splitter direction="rows" minSize={MIN_ROW} onResize={(top) => resize({ top })} />

        {/* Bottom Pane: Sino-Vietnamese */}
        <div className="pane-container pane-sv">
          <div className="pane-header">
            <span className="pane-title">{t("Sino-Vietnamese (Hán Việt)")}</span>
            {findButton('sv')}
          </div>

          {readingPane('sv')}
        </div>
      </section>

      <Splitter direction="columns" minSize={MIN_COLUMN} onResize={(left) => resize({ left })} />

      {/* Right Column: Vietnamese & Page Navigation */}
      <section className="column-right">
        <div className="pane-container pane-vn">
          <div className="pane-header">
            <span className="pane-title">
              <span className="pane-title-short">{t("Vietnamese")}</span>
              <span className="pane-title-extra">{t("Vietnamese Translation")}</span>
            </span>
            <div className="pane-header-actions">
              <div className="seg-pill" role="group" aria-label={t("Word segmentation mode")}>
                <button
                  type="button"
                  className={`seg-pill-btn ${frequencySegmentation && segmentationAvailable ? 'active' : ''}`}
                  disabled={!segmentationAvailable}
                  aria-pressed={frequencySegmentation && segmentationAvailable}
                  onClick={() => onSetSegmentation(true)}
                  title={
                    segmentationAvailable
                      ? t("Segment by word frequency: picks the likeliest word split across each line")
                      : t("Unavailable: this dictionary has no segment weights")
                  }
                >
                  {t("Freq")}
                </button>
                <button
                  type="button"
                  className={`seg-pill-btn ${!(frequencySegmentation && segmentationAvailable) ? 'active' : ''}`}
                  aria-pressed={!(frequencySegmentation && segmentationAvailable)}
                  onClick={() => onSetSegmentation(false)}
                  title={t("Segment greedily: matches the longest dictionary entry from left to right")}
                >
                  {t("Greedy")}
                </button>
              </div>
              {findButton('vn')}
              {/* Phones have no Ctrl+V: this replaces the text once the empty page's buttons are gone. */}
              <button className="btn-sm" onClick={onPaste} title={t("Replace the text with the clipboard's")}>
                {t("Paste")}
              </button>
              <button className="btn-sm" onClick={onCopyVietnamese} title={t("Copy Vietnamese text")}>
                {t("Copy")}
              </button>
            </div>
          </div>

          {readingPane('vn', (
            <div className="empty-actions">
              <p>{t("Paste Chinese text or open a text file to start.")}</p>
              <div className="empty-buttons">
                <button className="btn btn-primary" onClick={onPaste}>
                  {t("Paste text")}
                </button>
                <button className="btn" onClick={onOpenFile}>
                  {t("Open file")}
                </button>
              </div>
              <p className="empty-shortcuts">{t("or press Ctrl+V / Ctrl+O")}</p>
            </div>
          ))}

          {/* Page navigation controls right under Vietnamese output */}
          <PageControls
            currentPage={doc.currentPage}
            totalPages={doc.pages.length}
            onPageChange={onPageChange}
          />
        </div>
      </section>

      <ContentsPanel open={contentsOpen} chapters={doc.chapters} pages={doc.pages} canMark={doc.document !== null}
        getAnchor={currentChapterAnchor} onOpen={onOpenContents} onEdit={onEditChapter} onJump={(offset) => {
          if (window.matchMedia('(max-width: 900px)').matches) onCloseContents()
          onJumpToSource(offset)
        }} />

      {isMobile && selection && (
        <MobileSelectionToolbar
          selection={selection}
          flatTokens={flatTokens}
          workspaceRef={workspaceRef}
          onExpand={onExpand}
          onEdit={onEditSelection}
          onClose={onClearSelection}
        />
      )}
    </main>
  )
}
