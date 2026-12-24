import { useEffect, useEffectEvent, useState } from 'react'
import type { ChapterMarker } from '../chapterMarkers'
import { pageContainingOffset } from '../core/paginate'
import { useLocale } from '../locale'

interface ContentsPanelProps {
  open: boolean
  chapters: ChapterMarker[]
  pages: string[]
  canMark: boolean
  getAnchor: () => ChapterMarker | undefined
  onOpen: () => ChapterMarker[]
  onJump: (offset: number) => void
  onEdit: (offset: number, title: string | null) => boolean
}

export function ContentsPanel({ open, chapters, pages, canMark, getAnchor, onOpen, onJump, onEdit }: ContentsPanelProps) {
  const { t } = useLocale()
  const [draft, setDraft] = useState<ChapterMarker | null>(null)
  const [saveFailed, setSaveFailed] = useState(false)
  const [wasOpen, setWasOpen] = useState(open)

  if (open !== wasOpen) {
    setWasOpen(open)
    if (!open) {
      setDraft(null)
      setSaveFailed(false)
    }
  }

  function markChapter() {
    const anchor = getAnchor()
    if (!anchor) return
    const markers = open ? chapters : onOpen()
    setDraft(markers.find((chapter) => chapter.offset === anchor.offset) ?? anchor)
    setSaveFailed(false)
  }

  const handleMarkShortcut = useEffectEvent((event: KeyboardEvent) => {
    if (!canMark || !event.ctrlKey || !event.altKey || event.metaKey || event.shiftKey ||
        event.getModifierState('AltGraph') || event.key.toLowerCase() !== 'm' || document.querySelector('.modal-backdrop')) return
    const target = event.target
    if (target instanceof HTMLElement && (target.isContentEditable || target.closest('input, textarea, select'))) return
    event.preventDefault()
    if (!event.repeat) markChapter()
  })

  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => handleMarkShortcut(event)
    window.addEventListener('keydown', onKeyDown)
    return () => window.removeEventListener('keydown', onKeyDown)
  }, [])

  function edit(offset: number, title: string | null) {
    const saved = onEdit(offset, title)
    setSaveFailed(!saved)
    if (saved) setDraft(null)
  }

  return (
    <aside className="contents-panel" id="chapter-contents" data-open={open} inert={!open} aria-label={t('Contents')}>
      <div className="contents-panel-header">
        <h2>{t('Contents')}</h2>
        <button className="btn btn-primary contents-mark" type="button" disabled={!canMark}
          title={t('Mark chapter (Ctrl+Alt+M)')} aria-keyshortcuts="Control+Alt+M"
          onMouseDown={(e) => e.preventDefault()}
          onClick={markChapter}>
          {t('Mark chapter')}
        </button>
      </div>
      <div className="contents-panel-body">
        {draft && (
          <form className="chapter-form" key={draft.offset} onSubmit={(e) => {
            e.preventDefault()
            if (draft.title.trim()) edit(draft.offset, draft.title.trim())
          }}>
            <label>
              {t('Chapter title')}
              <input className="dict-input" value={draft.title} autoFocus
                onChange={(e) => setDraft({ ...draft, title: e.target.value })} />
            </label>
            <div className="novel-fix-actions">
              <button className="btn btn-primary" disabled={!draft.title.trim()}>{t('Save')}</button>
              <button className="btn" type="button" onClick={() => setDraft(null)}>{t('Cancel')}</button>
            </div>
          </form>
        )}
        {saveFailed && <p role="alert">{t('Could not save chapter markers.')}</p>}
        {chapters.length === 0 ? <p className="contents-empty">{t('Select a heading in the text, then choose Mark chapter.')}</p> : (
          <ul className="chapter-list">
            {chapters.map((chapter) => (
              <li key={chapter.offset}>
                <button className="chapter-link" onClick={() => onJump(chapter.offset)}>
                  <span className="chapter-title" title={chapter.title}>{chapter.title}</span>
                  <span className="chapter-page">{t('Page {0}', pageContainingOffset(pages, chapter.offset) + 1)}</span>
                </button>
                <details className="chapter-actions">
                  <summary aria-label={t('Chapter actions')}>⋯</summary>
                  <div>
                    <button className="btn-sm" onClick={(e) => {
                      e.currentTarget.closest('details')?.removeAttribute('open')
                      setDraft(chapter)
                    }}>{t('Rename')}</button>
                    <button className="btn-sm" onClick={() => edit(chapter.offset, null)}>{t('Remove')}</button>
                  </div>
                </details>
              </li>
            ))}
          </ul>
        )}
      </div>
    </aside>
  )
}
