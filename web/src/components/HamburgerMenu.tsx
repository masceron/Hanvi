import { useEffect, useId, useRef } from 'react'
import type { ReactNode } from 'react'
import type { Language, MessageKey } from '../i18n'
import { ChevronRightIcon, HamburgerIcon } from '../icons/SvgIcons'
import { useLocale } from '../locale'

const languages = [
  { value: 'en', name: 'English' },
  { value: 'vi', name: 'Tiếng Việt' },
] as const

function MenuSection({ label, name, children }: { label: string; name?: string; children: ReactNode }) {
  return (
    <details className="menu-submenu" name={name}>
      <summary className="menu-item">
        <span>{label}</span>
        <ChevronRightIcon className="menu-submenu-chevron" aria-hidden="true" />
      </summary>
      <div className="menu-submenu-items" role="group" aria-label={label}>
        {children}
      </div>
    </details>
  )
}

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
  const menuGroup = useId()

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

  function item(label: MessageKey, action: () => void, shortcut?: string) {
    return (
      <button type="button" className="menu-item" onClick={() => {
        action()
        onClose()
      }}>
        <span>{t(label)}</span>
        {shortcut && <span className="shortcut">{shortcut}</span>}
      </button>
    )
  }

  return (
    <div className="hamburger-container" ref={containerRef}>
      <button
        className="hamburger-btn"
        onClick={onToggle}
        type="button"
        title={t('Menu')}
        aria-expanded={isOpen}
      >
        <HamburgerIcon />
      </button>

      {isOpen && (
        <div className="dropdown-menu">
          {item('Open File…', onOpenFile, 'Ctrl+O')}
          {item('Recent Novels…', onOpenRecentNovels)}

          <MenuSection label={t('Paste…')} name={menuGroup}>
            {item('Replace text', () => onReadClipboard(), 'Ctrl+V')}
            {item('Append text', () => onReadClipboard(true), 'Ctrl+Shift+V')}
          </MenuSection>

          <MenuSection label={t('Save…')} name={menuGroup}>
            {item('To a new file', () => onSaveToFile(), 'Ctrl+S')}
            {item('To an existing file', () => onSaveToFile(true), 'Ctrl+Shift+S')}
          </MenuSection>

          {item('Copy Vietnamese', onCopyVietnamese, 'Ctrl+Shift+C')}

          <div className="menu-separator" />
          {item('Novel Fixes…', onOpenNovelFixes)}

          <MenuSection label={t('Dictionary')} name={menuGroup}>
            {item('Phrases…', onOpenPhrases, 'Ctrl+D')}
            {item('Global Names…', onOpenNames, 'Ctrl+Shift+D')}
            <div className="menu-separator" />
            {item('Choose Nameset…', onOpenNamesetChooser)}
            {item('Active Nameset Entries…', onOpenNamesetEntries)}
            {item('Namesets Manager…', onOpenNamesetsManager)}
            <div className="menu-separator" />
            {item('Recent Changes…', onOpenHistory, 'Ctrl+H')}
            {item('Reload Dictionary', onReloadDict)}
            {item('Re-convert', onReconvert, 'Ctrl+R')}
            <div className="menu-separator" />
            {item('Export Dictionary…', onExportDict)}
            {item('Import Dictionary…', onImportDict)}
            {item('Reset to Bundled Dictionary…', onResetDict)}
          </MenuSection>

          {item('Google Drive Sync…', onDriveSync)}
          <div className="menu-separator" />

          <MenuSection label={t('Settings')} name={menuGroup}>
            {item('Appearance…', onOpenAppearance)}
            <MenuSection label={t('Language')}>
              {languages.map(({ value, name }) => (
                <button
                  key={value}
                  className="menu-item"
                  type="button"
                  lang={value}
                  aria-pressed={language === value}
                  onClick={() => onSelectLanguage(value)}
                >
                  <span>{name}</span>
                  {language === value && <span aria-hidden="true">✓</span>}
                </button>
              ))}
            </MenuSection>
          </MenuSection>

          {storageNote && <div className="menu-note">{storageNote}</div>}
        </div>
      )}
    </div>
  )
}

