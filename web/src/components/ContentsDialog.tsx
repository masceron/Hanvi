import { useState } from 'react'
import type { ChapterMarker } from '../chapterMarkers'
import { pageContainingOffset } from '../core/paginate'
import { useLocale } from '../locale'
import { Modal } from './Modal'

interface ContentsDialogProps {
  chapters: ChapterMarker[]
  anchor?: ChapterMarker
  pages: string[]
  onJump: (offset: number) => void
  onEdit: (offset: number, title: string | null) => boolean
  onClose: () => void
}

export function ContentsDialog({ chapters, anchor, pages, onJump, onEdit, onClose }: ContentsDialogProps) {
  const { t } = useLocale()
  const [draft, setDraft] = useState<ChapterMarker | null>(null)
  const [saveFailed, setSaveFailed] = useState(false)

  function edit(offset: number, title: string | null) {
    const saved = onEdit(offset, title)
    setSaveFailed(!saved)
    if (saved) setDraft(null)
  }

  return (
    <Modal title={t('Contents')} className="contents-dialog" onClose={onClose}
      footer={(close) => <button className="btn close-popup-btn" onClick={close}>{t('Close')}</button>}>
      <div className="popup-body">
        <button className="btn" disabled={!anchor} onClick={() => {
          if (anchor) setDraft(chapters.find((chapter) => chapter.offset === anchor.offset) ?? anchor)
        }}>{t('Mark chapter')}</button>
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
        {chapters.length === 0 ? <p>{t('No chapters marked yet.')}</p> : (
          <ul className="novel-fixes-list">
            {chapters.map((chapter) => (
              <li key={chapter.offset}>
                <div className="chapter-title">{chapter.title}</div>
                <div className="novel-fix-context">{t('Page {0}', pageContainingOffset(pages, chapter.offset) + 1)}</div>
                <div className="novel-fix-actions">
                  <button className="btn" onClick={() => onJump(chapter.offset)}>{t('Go to chapter')}</button>
                  <button className="btn" onClick={() => setDraft(chapter)}>{t('Rename')}</button>
                  <button className="btn" onClick={() => edit(chapter.offset, null)}>{t('Remove')}</button>
                </div>
              </li>
            ))}
          </ul>
        )}
      </div>
    </Modal>
  )
}
