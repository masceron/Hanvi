import { useLocale } from '../locale'
import { useEffect, useRef } from 'react'
import { HamburgerIcon } from '../icons/SvgIcons'

interface HamburgerMenuProps {
  isOpen: boolean
  onToggle: () => void
  onClose: () => void
  onOpenFile: () => void
  onOpenRecentNovels: () => void
  onReadClipboard: () => void
  onSaveToFile: () => void
  onCopyVietnamese: () => void
  onOpenNamesetChooser: () => void
  onOpenNamesetEntries: () => void
  onOpenNamesetsManager: () => void
  onOpenPhrases: () => void
  onOpenNames: () => void
  onOpenHistory: () => void
  onOpenAppearance: () => void
  onToggleLanguage: () => void
  onReconvert: () => void
  onReloadDict: () => void
  onExportDict: () => void
  onImportDict: () => void
  onResetDict: () => void
  storageNote: string
  onDriveSync: () => void
}

export function HamburgerMenu({
  isOpen,
  onToggle,
  onClose,
  onOpenFile,
  onOpenRecentNovels,
  onReadClipboard,
  onSaveToFile,
  onCopyVietnamese,
  onOpenNamesetChooser,
  onOpenNamesetEntries,
  onOpenNamesetsManager,
  onOpenPhrases,
  onOpenNames,
  onOpenHistory,
  onOpenAppearance,
  onToggleLanguage,
  onReconvert,
  onReloadDict,
  onExportDict,
  onImportDict,
  onResetDict,
  storageNote,
  onDriveSync,
}: HamburgerMenuProps) {
  const { language, t } = useLocale()
  const nextLanguage = language === 'en' ? 'vi' : 'en'
  const nextLanguageName = nextLanguage === 'vi' ? 'Tiếng Việt' : 'English'
  const containerRef = useRef<HTMLDivElement>(null)

  useEffect(() => {
    function handleClickOutside(event: MouseEvent) {
      if (containerRef.current && !containerRef.current.contains(event.target as Node)) {
        onClose()
      }
    }
    if (isOpen) {
      document.addEventListener('mousedown', handleClickOutside)
    }
    return () => {
      document.removeEventListener('mousedown', handleClickOutside)
    }
  }, [isOpen, onClose])

  return (
    <div className="hamburger-container" ref={containerRef}>
      <button
        className="hamburger-btn"
        onClick={onToggle}
        title={t("Menu (File, Settings, Namesets)")}
        aria-expanded={isOpen}
      >
        <HamburgerIcon />
      </button>

      {isOpen && (
        <div className="dropdown-menu">
          <button
            className="menu-item"
            onClick={() => {
              onOpenFile()
              onClose()
            }}
          >
            <span>{t("Open File…")}</span>
            <span className="shortcut">Ctrl+O</span>
          </button>

          <button className="menu-item" onClick={() => {
            onOpenRecentNovels()
            onClose()
          }}>
            <span>{t("Recent Novels…")}</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onReadClipboard()
              onClose()
            }}
          >
            <span>{t("Read from Clipboard")}</span>
            <span className="shortcut">Ctrl+V</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onSaveToFile()
              onClose()
            }}
          >
            <span>{t("Save to File…")}</span>
            <span className="shortcut">Ctrl+S</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onCopyVietnamese()
              onClose()
            }}
          >
            <span>{t("Copy Vietnamese")}</span>
            <span className="shortcut">Ctrl+Shift+C</span>
          </button>

          <div className="menu-separator" />

          <button
            className="menu-item"
            onClick={() => {
              onOpenNamesetChooser()
              onClose()
            }}
          >
            <span>{t("Choose Nameset…")}</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onOpenNamesetEntries()
              onClose()
            }}
          >
            <span>{t("Active Nameset Entries…")}</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onOpenNamesetsManager()
              onClose()
            }}
          >
            <span>{t("Namesets Manager…")}</span>
          </button>

          <div className="menu-separator" />

          <button
            className="menu-item"
            onClick={() => {
              onOpenPhrases()
              onClose()
            }}
          >
            <span>{t("Dictionary: Phrases…")}</span>
            <span className="shortcut">Ctrl+D</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onOpenNames()
              onClose()
            }}
          >
            <span>{t("Dictionary: Global Names…")}</span>
            <span className="shortcut">Ctrl+Shift+D</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onOpenHistory()
              onClose()
            }}
          >
            <span>{t("Recent Changes…")}</span>
            <span className="shortcut">Ctrl+H</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onOpenAppearance()
              onClose()
            }}
          >
            <span>{t("Appearance…")}</span>
          </button>

          <button
            className="menu-item"
            type="button"
            onClick={onToggleLanguage}
            aria-label={t("Switch interface language to {0}", nextLanguageName)}
          >
            <span>{t("Language")}</span>
            <span lang={nextLanguage}>{nextLanguageName}</span>
          </button>

          <div className="menu-separator" />

          <button
            className="menu-item"
            onClick={() => {
              onReconvert()
              onClose()
            }}
          >
            <span>{t("Re-convert")}</span>
            <span className="shortcut">Ctrl+R</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onReloadDict()
              onClose()
            }}
          >
            <span>{t("Reload Dictionary")}</span>
          </button>

          <div className="menu-separator" />

          <button className="menu-item" onClick={() => { onDriveSync(); onClose() }}>
            <span>{t("Google Drive Sync…")}</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onExportDict()
              onClose()
            }}
          >
            <span>{t("Export Dictionary…")}</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onImportDict()
              onClose()
            }}
          >
            <span>{t("Import Dictionary…")}</span>
          </button>

          <button
            className="menu-item"
            onClick={() => {
              onResetDict()
              onClose()
            }}
          >
            <span>{t("Reset to Bundled Dictionary…")}</span>
          </button>

          {storageNote && <div className="menu-note">{storageNote}</div>}
        </div>
      )}
    </div>
  )
}

