import type { Language } from '../i18n'
import { useLocale } from '../locale'
import { HamburgerMenu } from './HamburgerMenu'

interface HeaderProps {
  isMenuOpen: boolean
  statusText: string
  isBusy: boolean
  contentsOpen: boolean
  canOpenContents: boolean
  onToggleContents: () => void
  hasUpdate?: boolean
  onApplyUpdate?: () => void
  onDismissUpdate?: () => void
  onToggleMenu: () => void
  onCloseMenu: () => void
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
  onDriveSync: () => void
  onExportDict: () => void
  onImportDict: () => void
  onResetDict: () => void
  storageNote: string
}

// Documents are not tabbed: the browser's own tabs do that, and the open document's
// name goes in the browser tab title.
export function Header({
  isMenuOpen,
  statusText,
  isBusy,
  contentsOpen,
  canOpenContents,
  onToggleContents,
  hasUpdate,
  onApplyUpdate,
  onDismissUpdate,
  onToggleMenu,
  onCloseMenu,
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
  onDriveSync,
  onExportDict,
  onImportDict,
  onResetDict,
  storageNote,
}: HeaderProps) {
  const { t } = useLocale()
  return (
    <header className="app-header">
      <HamburgerMenu
        isOpen={isMenuOpen}
        onToggle={onToggleMenu}
        onClose={onCloseMenu}
        onOpenFile={onOpenFile}
        onOpenRecentNovels={onOpenRecentNovels}
        onReadClipboard={onReadClipboard}
        onSaveToFile={onSaveToFile}
        onCopyVietnamese={onCopyVietnamese}
        onOpenNamesetChooser={onOpenNamesetChooser}
        onOpenNamesetEntries={onOpenNamesetEntries}
        onOpenNamesetsManager={onOpenNamesetsManager}
        onOpenPhrases={onOpenPhrases}
        onOpenNames={onOpenNames}
        onOpenHistory={onOpenHistory}
        onOpenNovelFixes={onOpenNovelFixes}
        onOpenAppearance={onOpenAppearance}
        onSelectLanguage={onSelectLanguage}
        onReconvert={onReconvert}
        onReloadDict={onReloadDict}
        onDriveSync={onDriveSync}
        onExportDict={onExportDict}
        onImportDict={onImportDict}
        onResetDict={onResetDict}
        storageNote={storageNote}
      />

      <div className="header-status">
        {hasUpdate && (
          <div className="update-pill" role="status">
            <button
              type="button"
              className="update-reload-btn"
              onClick={onApplyUpdate}
              title={t("Reload to apply the new version")}
            >
              {t("Update ready · Reload")}
            </button>
            <button
              type="button"
              className="update-dismiss-btn"
              onClick={onDismissUpdate}
              aria-label={t("Dismiss update notification")}
              title={t("Dismiss")}
            >
              ×
            </button>
          </div>
        )}
        {isBusy && <span className="busy-dot" />}
        <span className="status-label">{statusText}</span>
      </div>
      <button className="btn-sm contents-toggle" type="button" disabled={!canOpenContents && !contentsOpen}
        aria-expanded={contentsOpen} aria-controls="chapter-contents" aria-keyshortcuts="Control+L Alt+Shift+L"
        title={t('Contents (Alt+Shift+L)')}
        onMouseDown={(e) => e.preventDefault()} onClick={onToggleContents}>
        {t('Contents')}
      </button>
    </header>
  )
}
