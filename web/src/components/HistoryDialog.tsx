import { useLocale } from '../locale'
import type { Language, Translate } from '../i18n'
import { useCallback, useEffect, useState } from 'react'
import { core } from '../core/client'
import type { HistoryAction, NameSet } from '../core/types'
import { ConfirmDialog } from './ConfirmDialog'
import { Modal } from './Modal'

interface HistoryDialogProps {
  nameSets: NameSet[]
  onClose: (changed: boolean) => void
}

// Phrases hold several meanings separated by U+001F.
function shown(value: string | null) {
  return (value ?? '').split('\x1F').join(' / ')
}

function where(action: HistoryAction, nameSets: NameSet[], t: Translate) {
  if (action.kind === 'phrase') return t('Phrase')
  if (action.kind === 'variant') return t('Variant')
  if (action.kind === 'svReading') return t('Sino-Vietnamese')
  if (action.setId === -1) return t('Name')
  const set = nameSets.find((s) => s.id === action.setId)
  return set ? t('Nameset “{0}”', set.title) : t('Deleted nameset')
}

function describe(action: HistoryAction, t: Translate) {
  switch (action.change) {
    case 'add':
      return t('Added: {0}', shown(action.after))
    case 'delete':
      return t('Deleted: {0}', shown(action.before))
    case 'reorder':
      return t('Reordered: {0}', shown(action.after))
    case 'addMeaning':
      return t('Added meaning: {0}', action.meaning)
    case 'removeMeaning':
      return t('Removed meaning: {0}', action.meaning)
    case 'edit':
      return `${shown(action.before)} → ${shown(action.after)}`
  }
}

function stateText(action: HistoryAction, t: Translate) {
  switch (action.state) {
    case 'undoable':
      return ''
    case 'undone':
      return t('Undone')
    case 'changedLater':
      return t('Changed again by #{0}', action.changedBy)
    case 'changedOutside':
      return t('Changed outside Hanvi')
    case 'nameSetDeleted':
      return t('Nameset deleted')
    case 'writeFailed':
      return t('Could not write to the dictionary')
  }
}

function when(time: number, language: Language) {
  const date = new Date(time * 1000)
  const today = new Date().toDateString() === date.toDateString()
  return today
    ? date.toLocaleTimeString(language, { hour: '2-digit', minute: '2-digit' })
    : date.toLocaleString(language, { year: 'numeric', month: '2-digit', day: '2-digit', hour: '2-digit', minute: '2-digit' })
}

// Recent dictionary edits, newest first, each undoable while its entry still holds what the edit
// left there.
export function HistoryDialog({ nameSets, onClose }: HistoryDialogProps) {
  const { language, t } = useLocale()
  const [actions, setActions] = useState<HistoryAction[] | null>(null)
  const [selectedId, setSelectedId] = useState<number | null>(null)
  const [changed, setChanged] = useState(false)
  const [busy, setBusy] = useState(false)
  const [undoFailed, setUndoFailed] = useState(false)
  const [confirmingClear, setConfirmingClear] = useState(false)

  const reload = useCallback(
    () =>
      core.history().then((list) => {
        setActions(list)
        setSelectedId((id) => (list.some((a) => a.id === id) ? id : (list[0]?.id ?? null)))
      }),
    [],
  )

  useEffect(() => {
    void reload()
  }, [reload])

  const selected = actions?.find((a) => a.id === selectedId) ?? null

  async function undo(action: HistoryAction | null) {
    if (!action || action.state !== 'undoable' || busy) return
    setBusy(true)
    setUndoFailed(false)
    try {
      const result = await core.undo(action.id)
      if (result === 'undoable') setChanged(true)
      if (result === 'writeFailed') setUndoFailed(true)
      // Reloaded either way: the entry may have changed since the list was shown.
      await reload()
    } finally {
      setBusy(false)
    }
  }

  async function clear() {
    setBusy(true)
    try {
      await core.clearHistory()
      await reload()
    } finally {
      setBusy(false)
    }
  }

  function handleKey(e: React.KeyboardEvent) {
    if (!actions || actions.length === 0) return
    const index = actions.findIndex((a) => a.id === selectedId)
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault()
      const next = Math.max(0, Math.min(actions.length - 1, index + (e.key === 'ArrowDown' ? 1 : -1)))
      setSelectedId(actions[next].id)
    } else if (e.key === 'Enter') {
      e.preventDefault()
      void undo(selected)
    }
  }

  useEffect(() => {
    document.querySelector('.history-dialog tr.selected')?.scrollIntoView({ block: 'nearest' })
  }, [selectedId])

  return (
    <>
      <Modal
        title={t("Recent Changes")}
        className="history-dialog"
        onClose={() => onClose(changed)}
        footer={
          <>
            <span className="entries-count">
              {undoFailed
                ? t("Could not undo the change.")
                : actions === null
                  ? t("Loading…")
                  : actions.length === 0
                    ? t("No changes yet.")
                    : t("The last 500 changes are kept.")}
            </span>
            <button
              className="btn btn-danger-outline"
              disabled={busy || !actions || actions.length === 0}
              onClick={() => setConfirmingClear(true)}
            >
              {t("Clear History")}
            </button>
            <button
              className="btn btn-primary"
              disabled={busy || selected?.state !== 'undoable'}
              onClick={() => undo(selected)}
            >
              {t("Undo")}
            </button>
            <button className="btn close-popup-btn" onClick={() => onClose(changed)}>
              {t("Close")}
            </button>
          </>
        }
      >
        <div className="entries-list" tabIndex={0} onKeyDown={handleKey}>
          {/* Keep the table semantics when CSS stacks the rows on narrow screens. */}
          <table className="entries-table history-table" role="table">
            <thead role="rowgroup">
              <tr role="row">
                <th role="columnheader" scope="col">#</th>
                <th role="columnheader" scope="col">{t("When")}</th>
                <th role="columnheader" scope="col">{t("Entry")}</th>
                <th role="columnheader" scope="col">{t("Change")}</th>
                <th role="columnheader" scope="col">{t("Status")}</th>
              </tr>
            </thead>
            <tbody role="rowgroup">
              {actions?.map((action) => (
                <tr
                  key={action.id}
                  role="row"
                  className={[action.id === selectedId ? 'selected' : '', action.state === 'undoable' ? '' : 'inactive']
                    .join(' ')
                    .trim()}
                  onClick={() => setSelectedId(action.id)}
                  onDoubleClick={() => undo(action)}
                >
                  <td className="history-id" role="cell">{action.id}</td>
                  <td className="history-when" role="cell">{when(action.time, language)}</td>
                  <td className="history-entry" role="cell">
                    {where(action, nameSets, t)} <span className="cn-text">{action.original}</span>
                  </td>
                  <td className="history-change" role="cell" title={describe(action, t)}>
                    {describe(action, t)}
                  </td>
                  <td className="history-status" role="cell">{stateText(action, t)}</td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      </Modal>

      {confirmingClear && (
        <ConfirmDialog
          title={t("Clear history")}
          confirmLabel={t("Clear")}
          onConfirm={() => void clear()}
          onClose={() => setConfirmingClear(false)}
        >
          <p>
            {t("Forget every recorded change? The dictionary stays as it is, but none of these changes can be undone afterwards.")}
          </p>
        </ConfirmDialog>
      )}
    </>
  )
}
