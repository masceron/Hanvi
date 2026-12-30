import { useLocale } from '../locale'
import { useEffect, useState, type RefObject } from 'react'
import { ChevronLeftIcon, ChevronRightIcon, CloseIcon } from '../icons/SvgIcons'
import { selectedChinese, type FlatToken, type TokenSelection } from '../mobile'

interface MobileSelectionToolbarProps {
  selection: TokenSelection | null
  flatTokens: FlatToken[]
  workspaceRef: RefObject<HTMLElement | null>
  onExpand: (step: -1 | 1) => void
  onEdit: () => void
  onClose: () => void
}

// The width is set here, not in the stylesheet: positioning needs it before the toolbar renders.
const TOOLBAR_WIDTH = 252
const TOOLBAR_HEIGHT = 44

export function MobileSelectionToolbar({
  selection,
  flatTokens,
  workspaceRef,
  onExpand,
  onEdit,
  onClose,
}: MobileSelectionToolbarProps) {
  const { t } = useLocale()
  const [pos, setPos] = useState<{ top: number; left: number; visible: boolean } | null>(null)

  useEffect(() => {
    function update() {
      if (!selection || !workspaceRef.current || flatTokens.length === 0) {
        setPos(null)
        return
      }
      const workspaceEl = workspaceRef.current
      const anchorItem = flatTokens[selection.anchorIndex] ?? flatTokens[selection.startIndex]
      if (!anchorItem) {
        setPos(null)
        return
      }

      // Find canvas matching active role, or fallback to visible canvas
      const canvas =
        workspaceEl.querySelector(`.token-canvas.role-${selection.activeRole}`) ||
        workspaceEl.querySelector('.token-canvas.role-vn') ||
        workspaceEl.querySelector('.token-canvas')

      if (!canvas) return

      const anchorSpan = canvas.querySelector<HTMLElement>(
        `p[data-p="${anchorItem.pIdx}"] span[data-t="${anchorItem.tIdx}"]`,
      )

      if (!anchorSpan) return

      const rect = anchorSpan.getBoundingClientRect()
      if (rect.width === 0 && rect.height === 0) {
        return
      }

      // Hide if the anchor token is scrolled off screen
      const isVisible = rect.bottom >= 44 && rect.top <= window.innerHeight - 36

      const centerX = (rect.left + rect.right) / 2
      const posX = Math.max(
        8,
        Math.min(window.innerWidth - TOOLBAR_WIDTH - 8, centerX - TOOLBAR_WIDTH / 2),
      )

      // Keep position constant relative to the initial anchor token
      let posY = rect.top - TOOLBAR_HEIGHT - 8
      if (posY < 52) {
        posY = rect.bottom + 8
      }
      if (posY + TOOLBAR_HEIGHT > window.innerHeight - 36) {
        posY = Math.max(52, window.innerHeight - TOOLBAR_HEIGHT - 40)
      }

      setPos({ top: posY, left: posX, visible: isVisible })
    }

    update()
    const rafId = requestAnimationFrame(update)

    window.addEventListener('resize', update)
    window.addEventListener('scroll', update, true)

    return () => {
      cancelAnimationFrame(rafId)
      window.removeEventListener('resize', update)
      window.removeEventListener('scroll', update, true)
    }
  }, [selection, flatTokens, workspaceRef])

  if (!selection || !pos || !pos.visible) return null

  const text = selectedChinese(flatTokens, selection)
  const canExpandLeft = selection.startOffset !== undefined || selection.startIndex > 0
  const canExpandRight = selection.endOffset !== undefined || selection.endIndex < flatTokens.length - 1

  return (
    <div
      className="mobile-selection-toolbar"
      style={{
        position: 'fixed',
        top: `${pos.top}px`,
        left: `${pos.left}px`,
        width: `${TOOLBAR_WIDTH}px`,
        zIndex: 1000,
      }}
      onPointerDown={(e) => e.stopPropagation()}
      onClick={(e) => e.stopPropagation()}
    >
      <button
        type="button"
        className="mobile-toolbar-btn mobile-toolbar-arrow mobile-toolbar-arrow-left"
        disabled={!canExpandLeft}
        onClick={(e) => {
          e.preventDefault()
          e.stopPropagation()
          onExpand(-1)
        }}
        title={t("Expand selection left")}
        aria-label={t("Expand selection left")}
      >
        <ChevronLeftIcon />
      </button>

      <button
        type="button"
        className="mobile-toolbar-btn mobile-toolbar-edit"
        onClick={(e) => {
          e.preventDefault()
          e.stopPropagation()
          onEdit()
        }}
        title={t("Edit selected text")}
        aria-label={t("Edit selected text")}
      >
        <span>{t("Edit")}</span>
        <span className="mobile-toolbar-source" lang="zh">{text}</span>
      </button>

      <button
        type="button"
        className="mobile-toolbar-btn mobile-toolbar-arrow mobile-toolbar-arrow-right"
        disabled={!canExpandRight}
        onClick={(e) => {
          e.preventDefault()
          e.stopPropagation()
          onExpand(1)
        }}
        title={t("Expand selection right")}
        aria-label={t("Expand selection right")}
      >
        <ChevronRightIcon />
      </button>

      <button
        type="button"
        className="mobile-toolbar-btn mobile-toolbar-close"
        onClick={(e) => {
          e.preventDefault()
          e.stopPropagation()
          onClose()
        }}
        title={t("Clear selection")}
        aria-label={t("Clear selection")}
      >
        <CloseIcon />
      </button>
    </div>
  )
}
