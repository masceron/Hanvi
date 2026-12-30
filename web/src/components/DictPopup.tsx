import { useLocale } from '../locale'
import { errorMessage } from '../i18n'
import { useEffect, useRef, useState, type ReactNode } from 'react'
import { core } from '../core/client'
import { GLOBAL, Priority, type Lookup, type NameSet, type Token } from '../core/types'
import { ChevronLeftIcon, ChevronRightIcon, CloseIcon } from '../icons/SvgIcons'
import { Modal } from './Modal'

interface DictPopupProps {
  // Chinese text being edited: a token, or a selection spanning several.
  text: string
  tokens?: Token[]
  initialPicks?: ReadonlyMap<number, string>
  activeNameSet: NameSet | null
  // vn null goes back to the dictionary's translation.
  onOverride?: (token: Token, vn: string | null) => void
  onClose: (changed: boolean) => void
}

const ideograph = /^[\p{Unified_Ideograph}〇\uF900-\uFAFF\u{2F800}-\u{2FA1F}]$/u

// The picker counts code points. Occurrence fixes use UTF-16 offsets and require an exact token.
function containingToken(tokens: Token[], offset: number, length: number) {
  for (const token of tokens) {
    if (offset < token.cn.length) {
      if (!token.isRule && offset + length <= token.cn.length) return { token, offset }
      return undefined
    }
    offset -= token.cn.length
  }
}

// Translate the pieces separately, then save the reviewed result against the original token.
function SplitTranslation({ parts, onApply }: { parts: string[]; onApply: (vn: string) => void }) {
  const { t } = useLocale()
  const [draft, setDraft] = useState<string | null>(null)
  const [loading, setLoading] = useState(false)
  const [error, setError] = useState('')

  async function preview() {
    setLoading(true)
    setError('')
    try {
      const translations = await Promise.all(parts.map((part) => core.convertPlain(part, [])))
      setDraft(translations.map((part) => part.trim()).filter(Boolean).join(' '))
    } catch (err) {
      setError(t("Conversion error: {0}", errorMessage(err)))
    } finally {
      setLoading(false)
    }
  }

  if (draft === null) {
    return (
      <>
        <button className="btn" disabled={loading} onClick={preview}>{t("Split for this occurrence")}</button>
        {error && <div role="alert">{error}</div>}
      </>
    )
  }
  return (
    <form className="dict-sv-edit" onSubmit={(event) => {
      event.preventDefault()
      if (draft.trim()) onApply(draft.trim())
    }}>
      <label>{t("Translation for {0}", parts.join(' | '))}</label>
      <input className="dict-input" aria-label={t("Vietnamese")} value={draft}
        onChange={(event) => setDraft(event.target.value)} />
      <button className="btn btn-primary" disabled={!draft.trim()}>{t("Use here")}</button>
      <button type="button" className="btn" onClick={() => setDraft(null)}>{t("Cancel")}</button>
    </form>
  )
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

export function DictPopup({ text, tokens = [], initialPicks, activeNameSet, onOverride, onClose }: DictPopupProps) {
  const { t } = useLocale()
  const changed = useRef(false)
  const pendingSvSave = useRef<Promise<void> | null>(null)
  const [savingSv, setSavingSv] = useState(false)
  const [range, setRange] = useState<{ start: number; end: number } | null>(null)
  const [picks, setPicks] = useState(initialPicks)
  const characters = Array.from(text)
  const canSelect = characters.length > 1 && characters.some((char) => ideograph.test(char))
  const selected = range ? characters.slice(range.start, range.end).join('') : text
  const offset = range ? characters.slice(0, range.start).join('').length : 0
  const containing = containingToken(tokens, offset, selected.length)
  const token = containing?.token.cn === selected ? containing.token : undefined
  const picked = token ? picks?.get(token.id) ?? null : null

  function runSvSave(save: () => Promise<void>) {
    if (pendingSvSave.current) return
    setSavingSv(true)
    pendingSvSave.current = save().finally(() => {
      pendingSvSave.current = null
      setSavingSv(false)
    })
  }

  function pick(token: Token, vn: string | null) {
    setPicks((previous) => {
      const next = new Map(previous)
      if (vn === null) next.delete(token.id)
      else next.set(token.id, vn)
      return next
    })
    onOverride?.(token, vn)
  }

  const characterControls = canSelect && (
    <>
      <div className="dict-character-list" role="group" aria-label={t("Characters")}>
        {characters.map((char, index) => ideograph.test(char) ? (
          <button key={index} className="btn dict-character" disabled={savingSv}
            aria-label={t("Edit character {0}, position {1}", char, index + 1)}
            aria-pressed={range !== null && index >= range.start && index < range.end}
            onClick={() => setRange({ start: index, end: index + 1 })}>
            {char}
          </button>
        ) : <span key={index}>{char}</span>)}
      </div>
      {range ? (
        <div className="dict-range-actions">
          <button className="btn" aria-label={t("Expand selection left")}
            disabled={savingSv || range.start === 0 || !ideograph.test(characters[range.start - 1])}
            onClick={() => setRange({ ...range, start: range.start - 1 })}>
            <ChevronLeftIcon />
          </button>
          <button className="btn" disabled={savingSv} onClick={() => setRange(null)}>
            {t("Back to phrase")}
          </button>
          <button className="btn" aria-label={t("Expand selection right")}
            disabled={savingSv || range.end === characters.length || !ideograph.test(characters[range.end])}
            onClick={() => setRange({ ...range, end: range.end + 1 })}>
            <ChevronRightIcon />
          </button>
        </div>
      ) : <span className="dict-character-hint">{t("Select a character to edit part of this phrase")}</span>}
      {range && containing && !token && onOverride && (
        <SplitTranslation
          parts={[
            containing.token.cn.slice(0, containing.offset),
            selected,
            containing.token.cn.slice(containing.offset + selected.length),
          ].filter(Boolean)}
          onApply={(vn) => {
            changed.current = true
            pick(containing.token, vn)
            setRange(null)
          }}
        />
      )}
    </>
  )

  return (
    <Modal
      title={range && range.end === range.start + 1 ? t("Edit character") : t("Change name / phrase")}
      className="dict-popup"
      onClose={async () => {
        await pendingSvSave.current
        onClose(changed.current)
      }}
      footer={(close) => (
        <button className="btn close-popup-btn" onClick={close}>{t("Close")}</button>
      )}
    >
      <DictEntryEditor
        key={range ? `${range.start}:${range.end}` : text}
        text={selected}
        picked={picked}
        activeNameSet={activeNameSet}
        onPick={token && onOverride ? (vn) => pick(token, vn) : undefined}
        onChanged={() => { changed.current = true }}
        savingSv={savingSv}
        runSvSave={runSvSave}
        characterControls={characterControls}
      />
    </Modal>
  )
}

interface DictEntryEditorProps {
  text: string
  picked: string | null
  activeNameSet: NameSet | null
  onPick?: (vn: string | null) => void
  onChanged: () => void
  savingSv: boolean
  runSvSave: (save: () => Promise<void>) => void
  characterControls: ReactNode
}

function DictEntryEditor({ text, picked, activeNameSet, onPick, onChanged, savingSv, runSvSave,
  characterControls }: DictEntryEditorProps) {
  const { t } = useLocale()
  const [entry, setEntry] = useState<Lookup | null>(null)
  const [svDraft, setSvDraft] = useState<string | null>(null)
  const [svError, setSvError] = useState(false)

  const [storedName, setStoredName] = useState<string | null>(null)
  const [name, setName] = useState('')
  const [useNameSet, setUseNameSet] = useState(false)

  // "Only here": starts ticked when the word already has a pick, so that edits stay on it.
  const canPick = onPick !== undefined
  const [onlyHere, setOnlyHere] = useState(canPick && picked !== null)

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
    let current = true
    void core.lookup(text).then((found) => {
      if (!current) return
      setEntry(found)
      setStoredName(found.name)
      setName(found.name ?? '')
      // Like the desktop: names go to the active nameset unless the shown name is a global one.
      setUseNameSet(activeNameSet !== null && (found.nameFromNameSet || found.name === null))
      setPhrases(found.phrases)
      savedOrder.current = found.phrases
    })
    return () => { current = false }
  }, [text, activeNameSet])

  const nameTarget = useNameSet && activeNameSet ? activeNameSet.id : GLOBAL
  const trimmedName = name.trim()
  const currentSv = entry?.svCharacterReading
  const trimmedSv = svDraft?.trim()
  const validSv = Boolean(trimmedSv) && !/[ \t\r\n]/.test(trimmedSv ?? '')

  function saveSvReading() {
    if (currentSv === undefined || !trimmedSv || !validSv || trimmedSv === currentSv || savingSv) return
    setSvError(false)
    runSvSave(async () => {
      try {
        if (!await core.setSvReading(text, trimmedSv)) {
          setSvError(true)
          return
        }
        onChanged()
        setEntry((previous) => previous && { ...previous, svReading: trimmedSv, svCharacterReading: trimmedSv })
        setSvDraft(null)
      } catch {
        setSvError(true)
      }
    })
  }

  function pick(vn: string | null) {
    if (!onPick) return
    onChanged()
    onPick(vn)
  }

  // Each edit updates the popup first: the worker applies edits in order, so there is nothing to wait for.
  async function saveName() {
    if (onlyHere) {
      if (trimmedName && trimmedName !== picked) pick(trimmedName)
      return
    }
    if (!trimmedName || trimmedName === storedName) return
    onChanged()
    setStoredName(trimmedName)
    setName(trimmedName)
    await core.insertEntry(nameTarget, text, trimmedName, Priority.Name)
  }

  async function deleteName() {
    if (onlyHere) {
      pick(null)
      return
    }
    onChanged()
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
    onChanged()
    // The core puts a new meaning first and drops an existing copy of it.
    const updated = [meaning, ...phrases.filter((p) => p !== meaning)]
    setPhrases(updated)
    savedOrder.current = updated
    setNewMeaning('')
    await core.insertEntry(GLOBAL, text, meaning, Priority.Phrase)
  }

  async function removeMeaning(meaning: string) {
    onChanged()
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
    onChanged()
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
    onChanged()
    await core.reorderMeanings(text, order)
  }

  return (
    <div className="popup-body dict-editor">
      <div className="dict-hero-card">
        {characterControls || <div className="dict-original">{text}</div>}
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
  )
}
