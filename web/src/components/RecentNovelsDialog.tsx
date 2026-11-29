import type { RecentNovel } from '../recentNovels'
import { Modal } from './Modal'

interface RecentNovelsDialogProps {
  novels: RecentNovel[]
  problem: { fingerprint: string; message: string } | null
  isBusy: boolean
  onOpen: (novel: RecentNovel) => void
  onLocate: (novel: RecentNovel) => void
  onRemove: (fingerprint: string) => void
  onClose: () => void
}

export function RecentNovelsDialog({
  novels, problem, isBusy, onOpen, onLocate, onRemove, onClose,
}: RecentNovelsDialogProps) {
  return (
    <Modal title="Recent Novels" className="recent-novels-dialog" onClose={onClose}>
      <div className="popup-body recent-novels-list">
        {novels.length === 0 && <div className="empty-message">No recent novels</div>}
        {novels.map((novel) => (
          <div key={novel.fingerprint} className="recent-novel-row">
            <div className="recent-novel-actions">
              <button type="button" className="btn recent-novel-open" disabled={isBusy}
                onClick={() => onOpen(novel)}>
                <span>{novel.name}</span>
                <small>Page {novel.page + 1}</small>
              </button>
              <button type="button" className="btn" disabled={isBusy}
                onClick={() => onRemove(novel.fingerprint)} aria-label={`Remove ${novel.name} from Recents`}>
                Remove
              </button>
            </div>
            {problem?.fingerprint === novel.fingerprint && (
              <div className="recent-novel-actions">
                <span role="status">{problem.message}</span>
                <button type="button" className="btn" disabled={isBusy} onClick={() => onLocate(novel)}>
                  Locate File…
                </button>
              </div>
            )}
          </div>
        ))}
      </div>
    </Modal>
  )
}
