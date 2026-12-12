import { useLocale } from '../locale'
import type { Message } from '../i18n'
import type { RecentNovel } from '../recentNovels'
import { Modal } from './Modal'

interface RecentNovelsDialogProps {
  novels: RecentNovel[]
  problem: { fingerprint: string; message: Message } | null
  isBusy: boolean
  onOpen: (novel: RecentNovel) => void
  onLocate: (novel: RecentNovel) => void
  onRemove: (fingerprint: string) => void
  onDrive: () => void
  onClose: () => void
}

export function RecentNovelsDialog({
  novels, problem, isBusy, onOpen, onLocate, onRemove, onDrive, onClose,
}: RecentNovelsDialogProps) {
  const { t } = useLocale()
  return (
    <Modal title={t("Recent Novels")} className="recent-novels-dialog" onClose={onClose}
      footer={<button className="btn" onClick={onDrive}>{t("Drive novels")}</button>}>
      <div className="popup-body recent-novels-list">
        {novels.length === 0 && <div className="empty-message">{t("No recent novels")}</div>}
        {novels.map((novel) => (
          <div key={novel.fingerprint} className="recent-novel-row">
            <div className="recent-novel-actions">
              <button type="button" className="btn recent-novel-open" disabled={isBusy}
                onClick={() => onOpen(novel)}>
                <span title={novel.name}>{novel.name}</span>
                <small>{t("Page {0}", novel.page + 1)}</small>
              </button>
              <button type="button" className="btn" disabled={isBusy}
                onClick={() => onRemove(novel.fingerprint)} aria-label={t("Remove {0} from Recents", novel.name)}>
                {t("Remove")}
              </button>
            </div>
            {problem?.fingerprint === novel.fingerprint && (
              <div className="recent-novel-actions">
                <span role="status">{t(problem.message)}</span>
                <button type="button" className="btn" disabled={isBusy} onClick={() => onLocate(novel)}>
                  {t("Locate File…")}
                </button>
              </div>
            )}
          </div>
        ))}
      </div>
    </Modal>
  )
}
