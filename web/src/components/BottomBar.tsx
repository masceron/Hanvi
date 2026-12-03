import { useLocale } from '../locale'
import { useState } from 'react'
import { MAX_PAGE_LENGTH, MIN_PAGE_LENGTH, normalizePageLength } from '../core/paginate'

const PAGE_LENGTH_STEP = 500

interface BottomBarProps {
  progressPercent: number
  statusMessage: string
  activeNamesetTitle: string
  charPerPage: number
  onOpenNamesetChooser: () => void
  onCharPerPageChange: (chars: number) => void
}

export function BottomBar({
  progressPercent,
  statusMessage,
  activeNamesetTitle,
  charPerPage,
  onOpenNamesetChooser,
  onCharPerPageChange,
}: BottomBarProps) {
  const { t } = useLocale()
  const [pageLengthInput, setPageLengthInput] = useState<string | null>(null)
  const enteredLength = Number(pageLengthInput ?? charPerPage)
  const stepBase = Number.isInteger(enteredLength) && enteredLength > 0 ? enteredLength : charPerPage

  function commitPageLength(value: number) {
    setPageLengthInput(null)
    if (!Number.isInteger(value) || value <= 0) return
    const pageLength = normalizePageLength(value)
    if (pageLength !== charPerPage) onCharPerPageChange(pageLength)
  }

  function stepPageLength(direction: number) {
    const next = normalizePageLength(stepBase) + direction * PAGE_LENGTH_STEP
    commitPageLength(Math.max(MIN_PAGE_LENGTH, next))
  }

  return (
    <footer className="bottom-bar">
      <div className="bottom-left">
        <div className="progress-bar-container">
          <div
            className="progress-bar-fill"
            style={{ width: `${Math.min(100, Math.max(0, progressPercent))}%` }}
          />
        </div>
        <span className="bottom-status-text" title={statusMessage}>
          {statusMessage}
        </span>
      </div>

      <div className="bottom-right">
        <button
          className="btn current-nameset-btn"
          onClick={onOpenNamesetChooser}
          title={t("Active novel nameset (click to change)")}
        >
          {activeNamesetTitle || t("None")}
        </button>

        <div className="char-per-page-container" title={t("Characters per page")}>
          <label htmlFor="char-per-page" className="char-label">
            {t("Chars/page:")}
          </label>
          <div className="char-per-page-control">
            <input
              id="char-per-page"
              className="char-per-page-input"
              type="number"
              min={MIN_PAGE_LENGTH}
              max={MAX_PAGE_LENGTH}
              step={PAGE_LENGTH_STEP}
              aria-label={t("Characters per page")}
              value={pageLengthInput ?? charPerPage}
              onChange={(e) => setPageLengthInput(e.currentTarget.value)}
              onBlur={(e) => commitPageLength(e.currentTarget.valueAsNumber)}
              onKeyDown={(e) => {
                if (e.key === 'Enter') {
                  e.preventDefault()
                  e.stopPropagation()
                  e.currentTarget.blur()
                } else if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
                  e.preventDefault()
                  stepPageLength(e.key === 'ArrowUp' ? 1 : -1)
                }
              }}
            />
            <div
              className="char-per-page-steppers"
              onMouseDown={(e) => e.preventDefault()}
              onKeyDown={(e) => {
                if (e.key === 'Enter' || e.key === ' ') e.stopPropagation()
              }}
            >
              <button type="button" aria-label={t("Increase characters per page")} onClick={() => stepPageLength(1)}>
                ▴
              </button>
              <button type="button" aria-label={t("Decrease characters per page")} onClick={() => stepPageLength(-1)}>
                ▾
              </button>
            </div>
          </div>
        </div>
      </div>
    </footer>
  )
}

