import { useLocale } from '../locale'
import type { ReactNode } from 'react'
import { Modal } from './Modal'

interface ConfirmDialogProps {
  title: string
  confirmLabel: string
  // Offered besides confirming, e.g. exporting before a replace.
  extraAction?: { label: string; onClick: () => void }
  busy?: boolean
  danger?: boolean
  onConfirm: () => void
  onClose: () => void
  children: ReactNode
}

export function ConfirmDialog({ title, confirmLabel, extraAction, busy = false, danger = true, onConfirm, onClose, children }: ConfirmDialogProps) {
  const { t } = useLocale()
  return (
    <Modal
      title={title}
      className="confirm-dialog"
      onClose={onClose}
      footer={(close) => (
        <>
          <button className="btn close-popup-btn" autoFocus onClick={close}>
            {t("Cancel")}
          </button>
          {extraAction && (
            <button className="btn" disabled={busy} onClick={extraAction.onClick}>
              {extraAction.label}
            </button>
          )}
          <button
            className={`btn ${danger ? 'btn-danger' : 'btn-primary'}`}
            disabled={busy}
            onClick={() => {
              onConfirm()
              close()
            }}
          >
            {confirmLabel}
          </button>
        </>
      )}
    >
      <div className="popup-body confirm-body">{children}</div>
    </Modal>
  )
}
