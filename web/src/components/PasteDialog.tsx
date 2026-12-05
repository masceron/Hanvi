import { useLocale } from '../locale'
import { useState } from 'react'
import { Modal } from './Modal'

interface PasteDialogProps {
  append: boolean
  onText: (text: string) => void
  onClose: () => void
}

// Where the page may not read the clipboard itself (always over plain HTTP, and wherever the
// user declines), the text is pasted here instead; pasting converts it straight away.
export function PasteDialog({ append, onText, onClose }: PasteDialogProps) {
  const { t } = useLocale()
  const [text, setText] = useState('')

  return (
    <Modal
      title={t(append ? 'Append Chinese text' : 'Paste Chinese text')}
      className="paste-dialog"
      onClose={onClose}
      footer={(close) => (
        <>
          <button className="btn close-popup-btn" onClick={close}>
            {t("Cancel")}
          </button>
          <button
            className="btn btn-primary"
            disabled={!text.trim()}
            onClick={() => {
              onText(text)
              close()
            }}
          >
            {t(append ? 'Append text' : 'Convert')}
          </button>
        </>
      )}
    >
      {(close) => (
        <div className="popup-body">
          <p className="paste-hint">{t("Paste the text here: long-press and choose Paste, or press Ctrl+V.")}</p>
          <textarea
            className="paste-area cn-text"
            autoFocus
            value={text}
            placeholder={t("Chinese text…")}
            onChange={(e) => setText(e.target.value)}
            onPaste={(e) => {
              const pasted = e.clipboardData.getData('text/plain')
              if (!pasted.trim()) return
              e.preventDefault()
              onText(pasted)
              close()
            }}
          />
        </div>
      )}
    </Modal>
  )
}
