import { pageContainingOffset } from '../core/paginate'
import type { TokenOverride } from '../core/types'
import { useLocale } from '../locale'
import { Modal } from './Modal'

interface NovelFixesDialogProps {
  text: string
  pages: string[]
  fixes: TokenOverride[]
  onJump: (offset: number) => void
  onRemove: (fix: TokenOverride) => void
  onClose: () => void
}

export function NovelFixesDialog({ text, pages, fixes, onJump, onRemove, onClose }: NovelFixesDialogProps) {
  const { t } = useLocale()
  return (
    <Modal title={t('Novel Fixes')} className="novel-fixes-dialog" onClose={onClose}
      footer={(close) => <button className="btn close-popup-btn" onClick={close}>{t('Close')}</button>}>
      <div className="popup-body">
        {fixes.length === 0 ? <p>{t('No saved occurrence fixes for this novel.')}</p> : (
          <ul className="novel-fixes-list">
            {fixes.toSorted((a, b) => a.offset - b.offset).map((fix) => {
              const valid = fix.offset >= 0 && fix.offset < text.length
              const excerpt = valid ? text.slice(Math.max(0, fix.offset - 18), fix.offset + fix.cn.length + 18)
                .replace(/\s+/g, ' ').trim() : fix.cn
              return (
                <li key={JSON.stringify([fix.offset, fix.cn])}>
                  <div><strong className="cn-text">{fix.cn}</strong> → {fix.vn || t('Omitted')}</div>
                  <div className="novel-fix-context">
                    {valid && <span>{t('Page {0}', pageContainingOffset(pages, fix.offset) + 1)} · </span>}
                    <span className="cn-text">{excerpt}</span>
                  </div>
                  <div className="novel-fix-actions">
                    <button className="btn" disabled={!valid} onClick={() => onJump(fix.offset)}>{t('Go to passage')}</button>
                    <button className="btn" onClick={() => onRemove(fix)}>{t('Remove fix')}</button>
                  </div>
                </li>
              )
            })}
          </ul>
        )}
      </div>
    </Modal>
  )
}
