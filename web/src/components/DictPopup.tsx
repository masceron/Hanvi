import { useLocale } from '../locale'
import { useEffect, useRef, useState } from 'react'
import { core } from '../core/client'
import { GLOBAL, Priority, type Lookup, type NameSet, type Token } from '../core/types'
import { CloseIcon } from '../icons/SvgIcons'
import { Modal } from './Modal'

interface DictPopupProps {
  // Chinese text being edited: a token, or a selection spanning several.
  text: string
  // The token the popup was opened on, when it is exactly that one token: with "Only here" ticked,
  // edits then pick its translation for this occurrence instead of changing the dictionary.
  token?: Token
  // The translation picked for that occurrence, if any.
  picked?: string | null
  activeNameSet: NameSet | null
  // vn null goes back to the dictionary's translation. Required for `token` to be used. The page
  // shows the pick once the popup closes, like dictionary edits.
  onOverride?: (token: Token, vn: string | null) => void
  onClose: (changed: boolean) => void
}

// Capitalization modes of the desktop popup: 0 lowercases everything, 1-3 capitalize that many
// leading words, 4 capitalizes every word.
const CAPITALIZE_MODES = [
  { mode: 0, label: 'None' as const },
  { mode: 1 },
  { mode: 2 },
  { mode: 3 },
  { mode: 4, label: 'All' as const },
]

function capitalize(text: string, mode: number): string {
  return text
    .split(' ')
    .map((word, i) => {
      const lower = word.toLowerCase()
      const upper = mode === 4 || (mode > 0 && i < mode)
      return upper && lower ? lower[0].toUpperCase() + lower.slice(1) : lower
    })
    .join(' ')
}

function CapitalizeRow({ value, onChange }: { value: string; onChange: (text: string) => void }) {
  const { t } = useLocale()
  return (
    <div className="capitalize-row">
      <span className="capitalize-label">{t("Capitalize")}</span>
      <div className="capitalize-segmented">
        {CAPITALIZE_MODES.map(({ mode, label }) => (
          <button
            key={mode}
            type="button"
            className="cap-segment-btn"
            disabled={!value}
            onClick={() => onChange(capitalize(value, mode))}
          >
            {label ? t(label) : mode}
          </button>
        ))}
      </div>
    </div>
  )
}

export function DictPopup({ text, token, picked: initialPick = null, activeNameSet, onOverride, onClose }: DictPopupProps) {
  const { t } = useLocale()
  const [entry, setEntry] = useState<Lookup | null>(null)
  const [changed, setChanged] = useState(false)
  const changedRef = useRef(false)
  useEffect(() => {
    changedRef.current = changed
  }, [changed])

  const [svDraft, setSvDraft] = useState<string | null>(null)
  const [svError, setSvError] = useState(false)
  const [savingSv, setSavingSv] = useState(false)
  const pendingSvSave = useRef<Promise<void> | null>(null)

  const [storedName, setStoredName] = useState<string | null>(null)
  const [name, setName] = useState('')
  const [useNameSet, setUseNameSet] = useState(false)

  // "Only here": starts ticked when the word already has a pick, so that edits stay on it.
  const canPick = token !== undefined && onOverride !== undefined
  const [onlyHere, setOnlyHere] = useState(canPick && initialPick !== null)
  // The occurrence's picked translation, or null while it follows the dictionary.
  const [picked, setPicked] = useState<string | null>(initialPick)

  const [phrases, setPhrases] = useState<string[]>([])
  const [newMeaning, setNewMeaning] = useState('')
  // Index of the chip being dragged; a ref too, as dragover fires faster than React re-renders.
  const [dragIndex, setDragIndex] = useState<number | null>(null)
  const dragging = useRef<number | null>(null)
  // Order as last saved, to tell whether a drag actually moved anything.
  const savedOrder = useRef<string[]>([])
  const currentOrder = useRef<string[]>([])
  useEffect(() => {
    currentOrder.current = phrases
  }, [phrases])

  useEffect(() => {
    void core.lookup(text).then((found) => {
      setEntry(found)
      setStoredName(found.name)
      setName(found.name ?? '')
      // Like the desktop: names go to the active nameset unless the shown name is a global one.
      setUseNameSet(activeNameSet !== null && (found.nameFromNameSet || found.name === null))
      setPhrases(found.phrases)
      savedOrder.current = found.phrases
    })
  }, [text, activeNameSet])

  const nameTarget = useNameSet && activeNameSet ? activeNameSet.id : GLOBAL
  const trimmedName = name.trim()
  const currentSv = entry?.svCharacterReading
  const trimmedSv = svDraft?.trim()
  const validSv = Boolean(trimmedSv) && !/[ \t\r\n]/.test(trimmedSv ?? '')

  function saveSvReading() {
    if (currentSv === undefined || !trimmedSv || !validSv || trimmedSv === currentSv || pendingSvSave.current) return
    setSavingSv(true)
    setSvError(false)
    pendingSvSave.current = core
      .setSvReading(text, trimmedSv)
      .then((saved) => {
        if (!saved) {
          setSvError(true)
          return
        }
        changedRef.current = true
        setChanged(true)
        setEntry((previous) => previous && { ...previous, svReading: trimmedSv, svCharacterReading: trimmedSv })
        setSvDraft(null)
      })
      .catch(() => setSvError(true))
      .finally(() => {
        pendingSvSave.current = null
        setSavingSv(false)
      })
  }

  function pick(vn: string | null) {
    if (!token || !onOverride) return
    setChanged(true)
    setPicked(vn)
    onOverride(token, vn)
  }

  // Each edit updates the popup first: the worker applies edits in order, so there is nothing to wait for.
  async function saveName() {
    if (onlyHere) {
      if (trimmedName && trimmedName !== picked) pick(trimmedName)
      return
    }
    if (!trimmedName || trimmedName === storedName) return
    setChanged(true)
    setStoredName(trimmedName)
    setName(trimmedName)
    await core.insertEntry(nameTarget, text, trimmedName, Priority.Name)
  }

  async function deleteName() {
    if (onlyHere) {
      pick(null)
      return
    }
    setChanged(true)
    setStoredName(null)
    setName('')
    await core.removeEntry(nameTarget, text, Priority.Name)
  }

  async function addMeaning() {
    const meaning = newMeaning.trim()
    if (!meaning) return
    if (onlyHere) {
      setNewMeaning('')
      pick(meaning)
      return
    }
    setChanged(true)
    // The core puts a new meaning first and drops an existing copy of it.
    const updated = [meaning, ...phrases.filter((p) => p !== meaning)]
    setPhrases(updated)
    savedOrder.current = updated
    setNewMeaning('')
    await core.insertEntry(GLOBAL, text, meaning, Priority.Phrase)
  }

  async function removeMeaning(meaning: string) {
    setChanged(true)
    const updated = phrases.filter((p) => p !== meaning)
    setPhrases(updated)
    savedOrder.current = updated
    await core.removeMeaning(text, meaning)
  }

  async function deletePhrase() {
    if (onlyHere) {
      pick(null)
      return
    }
    setChanged(true)
    setPhrases([])
    savedOrder.current = []
    await core.removeEntry(GLOBAL, text, Priority.Phrase)
  }

  function startDrag(index: number) {
    dragging.current = index
    setDragIndex(index)
  }

  // Dragging a chip over another moves it there.
  function dragOver(index: number) {
    const from = dragging.current
    if (from === null || from === index) return
    setPhrases((prev) => {
      const updated = [...prev]
      const [moved] = updated.splice(from, 1)
      updated.splice(index, 0, moved)
      return updated
    })
    dragging.current = index
    setDragIndex(index)
  }

  // Saves the order once the chip is dropped (on drop, or on dragend when dropped elsewhere).
  async function finishDrag() {
    dragging.current = null
    setDragIndex(null)
    const order = currentOrder.current
    if (order.every((p, i) => p === savedOrder.current[i])) return
    savedOrder.current = order
    setChanged(true)
    await core.reorderMeanings(text, order)
  }

  return (
    <Modal
      title={t("Change name / phrase")}
      className="dict-popup"
      onClose={async () => {
        await pendingSvSave.current
        onClose(changedRef.current)
      }}
      footer={(close) => (
        <button className="btn close-popup-btn" onClick={close}>
          {t("Close")}
        </button>
      )}
    >
      <div className="popup-body dict-editor">
        <div className="dict-hero-card">
          <div className="dict-original">{text}</div>
          <div className="dict-sv-pill">
            <span className="dict-sv-label">{t("Sino-Vietnamese")}</span>
            <span className="dict-sv-text">{currentSv === '' ? t("No reading") : (entry?.svReading ?? '…')}</span>
          </div>
          {currentSv !== undefined && svDraft === null && (
            <button className="btn" title={t("Save the reading in the dictionary")} onClick={() => setSvDraft(currentSv)}>
              {currentSv ? t("Edit reading…") : t("Add reading…")}
            </button>
          )}
          {svDraft !== null && (
            <form
              className="dict-sv-edit"
              onSubmit={(e) => {
                e.preventDefault()
                saveSvReading()
              }}
            >
              <input
                className="dict-input"
                aria-label={t("Sino-Vietnamese dictionary reading")}
                value={svDraft}
                disabled={savingSv}
                onChange={(e) => setSvDraft(e.target.value)}
                autoFocus
              />
              <button className="btn btn-primary" disabled={savingSv || !validSv || trimmedSv === currentSv}>
                {t("Save reading")}
              </button>
              <button
                type="button"
                className="btn"
                disabled={savingSv}
                onClick={() => {
                  setSvDraft(null)
                  setSvError(false)
                }}
              >
                {t("Cancel")}
              </button>
            </form>
          )}
          {trimmedSv && !validSv && <div role="status">{t("Enter one syllable without spaces.")}</div>}
          {svError && <div role="alert">{t("Could not save the reading.")}</div>}
        </div>

        <label
          className={`nameset-toggle only-here-toggle ${canPick ? '' : 'disabled'}`}
          title={
            canPick
              ? t("Name and phrase edits pick the translation of this occurrence only")
              : t("Open the popup on a single word to change only that occurrence")
          }
        >
          <input type="checkbox" checked={onlyHere} disabled={!canPick} onChange={(e) => setOnlyHere(e.target.checked)} />
          <span>{picked === null ? t('Only here') : t('Only here (picked: {0})', picked)}</span>
        </label>

        <section className="dict-card">
          <div className="dict-card-header">
            <span className="dict-card-title">{t("Name")}</span>
          </div>
          <input
            className="dict-input"
            value={name}
            placeholder={t("No name")}
            disabled={!entry}
            onChange={(e) => setName(e.target.value)}
            onKeyDown={(e) => e.key === 'Enter' && void saveName()}
          />
          <label className={`nameset-toggle ${activeNameSet ? '' : 'disabled'}`}>
            <input
              type="checkbox"
              checked={useNameSet}
              disabled={!activeNameSet || onlyHere}
              onChange={(e) => setUseNameSet(e.target.checked)}
            />
            <span>{activeNameSet ? t("Use current nameset ({0})", activeNameSet.title) : t("Use current nameset")}</span>
          </label>
          <CapitalizeRow value={name} onChange={setName} />
          <div className="dict-actions">
            <button className="btn" disabled={!entry} onClick={() => setName(entry?.svReading ?? '')}>
              {t("Use SV reading")}
            </button>
            <button
              className="btn btn-primary"
              disabled={!trimmedName || trimmedName === (onlyHere ? picked : storedName)}
              onClick={saveName}
            >
              {onlyHere ? t("Use here") : t("Save")}
            </button>
            <button
              className="btn btn-danger-outline"
              disabled={onlyHere ? picked === null : storedName === null}
              onClick={deleteName}
            >
              {onlyHere ? t("Remove pick") : t("Delete")}
            </button>
          </div>
        </section>

        <section className="dict-card">
          <div className="dict-card-header">
            <span className="dict-card-title">{t("Phrase")}</span>
          </div>
          <div
            className="chip-list"
            onDragOver={(e) => dragging.current !== null && e.preventDefault()}
            onDrop={(e) => {
              e.preventDefault()
              void finishDrag()
            }}
          >
            {phrases.length === 0 && <span className="chip-empty">{t("No meanings")}</span>}
            {phrases.map((meaning, i) => (
              <span
                key={meaning}
                className={`chip ${
                  (onlyHere ? meaning === picked : i === 0) ? 'chip-default' : ''
                } ${onlyHere ? 'chip-pickable' : ''} ${i === dragIndex ? 'dragging' : ''}`}
                draggable={!onlyHere}
                title={
                  onlyHere ? t("Use here") : i === 0 ? t("Default meaning (drag to reorder)") : t("Drag to reorder")
                }
                onClick={onlyHere ? () => pick(meaning) : undefined}
                onDragStart={(e) => {
                  e.dataTransfer.effectAllowed = 'move'
                  e.dataTransfer.setData('text/plain', meaning)
                  startDrag(i)
                }}
                onDragOver={() => dragOver(i)}
                onDragEnd={finishDrag}
              >
                <span>{meaning}</span>
                {!onlyHere && (
                  <button
                    type="button"
                    className="chip-remove"
                    title={t("Remove this meaning")}
                    onClick={(e) => {
                      e.stopPropagation()
                      void removeMeaning(meaning)
                    }}
                  >
                    <CloseIcon width={10} height={10} />
                  </button>
                )}
              </span>
            ))}
          </div>
          <input
            className="dict-input"
            value={newMeaning}
            placeholder={t("New meaning…")}
            disabled={!entry}
            onChange={(e) => setNewMeaning(e.target.value)}
            onKeyDown={(e) => e.key === 'Enter' && void addMeaning()}
          />
          <CapitalizeRow value={newMeaning} onChange={setNewMeaning} />
          <div className="dict-actions">
            <button className="btn" disabled={!entry} onClick={() => setNewMeaning(entry?.svReading ?? '')}>
              {t("Use SV reading")}
            </button>
            <button className="btn btn-primary" disabled={!newMeaning.trim()} onClick={addMeaning}>
              {onlyHere ? t("Use here") : t("Add")}
            </button>
            <button
              className="btn btn-danger-outline"
              disabled={onlyHere ? picked === null : phrases.length === 0}
              onClick={deletePhrase}
            >
              {onlyHere ? t("Remove pick") : t("Delete")}
            </button>
          </div>
        </section>
      </div>
    </Modal>
  )
}
