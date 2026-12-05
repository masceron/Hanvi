import { useLocale } from '../locale'
import { useEffect, useRef } from 'react'
import { ChevronLeftIcon, ChevronRightIcon, CloseIcon } from '../icons/SvgIcons'

interface FindBarProps {
  searchQuery: string
  onSearchChange: (q: string) => void
  matchCount: number
  currentMatchIndex: number
  onNext: () => void
  onPrevious: () => void
  onClose: () => void
  allPages?: boolean
  onAllPagesChange?: (enabled: boolean) => void
}

export function FindBar({
  searchQuery,
  onSearchChange,
  matchCount,
  currentMatchIndex,
  onNext,
  onPrevious,
  onClose,
  allPages,
  onAllPagesChange,
}: FindBarProps) {
  const { t } = useLocale()
  const inputRef = useRef<HTMLInputElement>(null)

  useEffect(() => {
    inputRef.current?.focus({ preventScroll: true })
    inputRef.current?.select()
  }, [])

  const matchText =
    searchQuery === ''
      ? ''
      : matchCount === 0
        ? t("No matches")
        : t('{0} of {1}', currentMatchIndex + 1, matchCount)

  return (
    <div className="findbar" onClick={(e) => e.stopPropagation()}>
      <input
        ref={inputRef}
        type="text"
        placeholder={t(allPages ? 'Find in novel...' : 'Find in page...')}
        value={searchQuery}
        onChange={(e) => onSearchChange(e.target.value)}
        onKeyDown={(e) => {
          if (e.key !== 'Enter' || e.nativeEvent.isComposing) return
          e.preventDefault()
          e.stopPropagation()
          if (e.shiftKey) onPrevious()
          else onNext()
        }}
      />
      {onAllPagesChange && (
        <label className="find-scope">
          <input type="checkbox" checked={allPages} onChange={(e) => {
            onAllPagesChange(e.target.checked)
            inputRef.current?.focus({ preventScroll: true })
          }} />
          {t('All pages')}
        </label>
      )}
      <span className="matches-label">{matchText}</span>
      <button
        className="findbar-btn"
        disabled={matchCount === 0}
        onClick={onPrevious}
        title={t("Previous match (Shift+Enter)")}
      >
        <ChevronLeftIcon />
      </button>
      <button
        className="findbar-btn"
        disabled={matchCount === 0}
        onClick={onNext}
        title={t("Next match (Enter)")}
      >
        <ChevronRightIcon />
      </button>
      <button className="findbar-btn close-find-btn" onClick={onClose} title={t("Close (Esc)")}>
        <CloseIcon />
      </button>
    </div>
  )
}

