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
}

export function FindBar({
  searchQuery,
  onSearchChange,
  matchCount,
  currentMatchIndex,
  onNext,
  onPrevious,
  onClose,
}: FindBarProps) {
  const inputRef = useRef<HTMLInputElement>(null)

  useEffect(() => {
    inputRef.current?.focus({ preventScroll: true })
    inputRef.current?.select()
  }, [])

  const matchText =
    searchQuery === ''
      ? ''
      : matchCount === 0
        ? 'No matches'
        : `${currentMatchIndex + 1} of ${matchCount}`

  return (
    <div className="findbar" onClick={(e) => e.stopPropagation()}>
      <input
        ref={inputRef}
        type="text"
        placeholder="Find in page..."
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
      <span className="matches-label">{matchText}</span>
      <button
        className="findbar-btn"
        disabled={matchCount === 0}
        onClick={onPrevious}
        title="Previous match (Shift+Enter)"
      >
        <ChevronLeftIcon />
      </button>
      <button
        className="findbar-btn"
        disabled={matchCount === 0}
        onClick={onNext}
        title="Next match (Enter)"
      >
        <ChevronRightIcon />
      </button>
      <button className="findbar-btn close-find-btn" onClick={onClose} title="Close (Esc)">
        <CloseIcon />
      </button>
    </div>
  )
}

