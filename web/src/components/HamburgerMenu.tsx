import { useEffect, useRef } from 'react'
import type { Language } from '../i18n'
import { ChevronRightIcon, HamburgerIcon } from '../icons/SvgIcons'
import { useLocale } from '../locale'

const languages = [
  { value: 'en', name: 'English' },
  { value: 'vi', name: 'Tiếng Việt' },
] as const

interface HamburgerMenuProps {
  isOpen: boolean
  onToggle: () => void
  onClose: () => void
  onOpenFile: () => void
  onOpenRecentNovels: () => void
  onReadClipboard: (append?: boolean) => void
  onSaveToFile: (append?: boolean) => void
  onCopyVietnamese: () => void
  onOpenNamesetChooser: () => void
  onOpenNamesetEntries: () => void
  onOpenNamesetsManager: () => void
  onOpenPhrases: () => void
  onOpenNames: () => void
  onOpenHistory: () => void
  onOpenNovelFixes: () => void
  onOpenAppearance: () => void
  onSelectLanguage: (language: Language) => void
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
  onOpenNovelFixes,
  onOpenAppearance,
  onSelectLanguage,
  onReconvert,
  onReloadDict,
  onExportDict,
  onImportDict,
  onResetDict,
  storageNote,
  onDriveSync,
}: HamburgerMenuProps) {
  const { language, t } = useLocale()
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

          <button className="menu-item" onClick={() => {
            onOpenNovelFixes()
            onClose()
          }}>
            <span>{t('Novel Fixes…')}</span>
          </button>

          <details className="menu-submenu">
            <summary className="menu-item">
              <span>{t('Paste…')}</span>
              <ChevronRightIcon className="menu-submenu-chevron" aria-hidden="true" />
            </summary>
            <div role="group" aria-label={t('Paste…')}>
              <button className="menu-item menu-submenu-option" onClick={() => {
                onReadClipboard()
                onClose()
              }}>
                <span>{t('Replace text')}</span>
                <span className="shortcut">Ctrl+V</span>
              </button>
              <button className="menu-item menu-submenu-option" onClick={() => {
                onReadClipboard(true)
                onClose()
              }}>
                <span>{t('Append text')}</span>
                <span className="shortcut">Ctrl+Shift+V</span>
              </button>
            </div>
          </details>

          <details className="menu-submenu">
            <summary className="menu-item">
              <span>{t('Save…')}</span>
              <ChevronRightIcon className="menu-submenu-chevron" aria-hidden="true" />
            </summary>
            <div role="group" aria-label={t('Save…')}>
              <button className="menu-item menu-submenu-option" onClick={() => {
                onSaveToFile()
                onClose()
              }}>
                <span>{t('To a new file')}</span>
                <span className="shortcut">Ctrl+S</span>
              </button>
              <button className="menu-item menu-submenu-option" onClick={() => {
                onSaveToFile(true)
                onClose()
              }}>
                <span>{t('To an existing file')}</span>
                <span className="shortcut">Ctrl+Shift+S</span>
              </button>
            </div>
          </details>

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

          <details className="menu-submenu">
            <summary className="menu-item">
              <span>{t('Language')}</span>
              <ChevronRightIcon className="menu-submenu-chevron" aria-hidden="true" />
            </summary>
            <div role="group" aria-label={t('Language')}>
              {languages.map(({ value, name }) => (
                <button
                  key={value}
                  className="menu-item menu-submenu-option"
                  type="button"
                  lang={value}
                  aria-pressed={language === value}
                  onClick={() => onSelectLanguage(value)}
                >
                  <span>{name}</span>
                  {language === value && <span aria-hidden="true">✓</span>}
                </button>
              ))}
            </div>
          </details>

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

