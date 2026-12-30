import { useLocale } from '../locale'
import { useEffect, useRef, useState, type ReactNode } from 'react'
import { core } from '../core/client'
import { GLOBAL, Priority, type Lookup, type NameSet, type Token } from '../core/types'
import { CloseIcon } from '../icons/SvgIcons'
import { Modal } from './Modal'

interface DictPopupProps {
  // Chinese text being edited: a token, or a selection spanning several.
  text: string
  tokens?: Token[]
  initialPicks?: ReadonlyMap<number, string>
  canChooseCharacter?: boolean
  activeNameSet: NameSet | null
  // vn null goes back to the dictionary's translation.
  onOverride?: (token: Token, vn: string | null) => void
  onClose: (changed: boolean) => void
}

function editableCharacters(text: string, tokens: Token[]) {
  const tokenStarts = new Map<number, Token>()
  let offset = 0
  for (const token of tokens) {
    if (token.cn) tokenStarts.set(offset, token)
    offset += token.cn.length
  }
  offset = 0
  return Array.from(text, (character, index) => {
    const token = tokenStarts.get(offset)
    offset += character.length
    return { character, index, token: token?.cn === character ? token : undefined }
  }).filter(({ character }) => /^[\p{Unified_Ideograph}〇\uF900-\uFAFF\u{2F800}-\u{2FA1F}]$/u.test(character))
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

export function DictPopup({ text, tokens = [], initialPicks, canChooseCharacter, activeNameSet, onOverride, onClose }: DictPopupProps) {
  const { t } = useLocale()
  const changed = useRef(false)
  const pendingSvSave = useRef<Promise<void> | null>(null)
  const [savingSv, setSavingSv] = useState(false)
  const [picker, setPicker] = useState<number | 'open' | null>(null)
  const [picks, setPicks] = useState(initialPicks)
  const characters = canChooseCharacter || picker !== null ? editableCharacters(text, tokens) : []
  const character = typeof picker === 'number' ? characters[picker] : undefined
  const token = character ? character.token : tokens.length === 1 ? tokens[0] : undefined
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

  const characterControls = characters.length > 0 && characters[0].character !== text && (
    <>
      {character ? (
        <button className="btn" disabled={savingSv} onClick={() => setPicker(null)}>
          {t("Back to phrase")}
        </button>
      ) : (
        <button className="btn" aria-expanded={picker !== null} disabled={savingSv}
          onClick={() => setPicker(picker === null ? 'open' : null)}>
          {t("Characters")}
        </button>
      )}
      {picker !== null && (
        <div className="dict-character-list" role="group" aria-label={t("Characters")}>
          {characters.map((item, index) => (
            <button key={item.index} className="btn dict-character" disabled={savingSv}
              aria-label={t("Edit character {0}, position {1}", item.character, item.index + 1)}
              aria-pressed={index === picker} onClick={() => setPicker(index)}>
              {item.character}
            </button>
          ))}
        </div>
      )}
    </>
  )

  return (
    <Modal
      title={character ? t("Edit character") : t("Change name / phrase")}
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
        key={character ? character.index : text}
        text={character?.character ?? text}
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
  const [draft, setDraft] = useState<{ kind: 'reading' | 'variant'; value: string } | null>(null)
  const [saveError, setSaveError] = useState(false)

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
  const canonical = entry?.variantOf ?? ''
  const readingKey = !currentSv && canonical ? canonical : text
  const value = draft?.value.trim() ?? ''
  const editingVariant = draft?.kind === 'variant'
  const valid = editingVariant
    ? Array.from(value).length === 1 && value !== text && value !== canonical
    : value !== '' && !/[ \t\r\n]/.test(value) && value !== currentSv

  function saveCharacter(removeVariant = false) {
    if (!draft || savingSv || (!valid && !removeVariant)) return
    setSaveError(false)
    runSvSave(async () => {
      try {
        const saved = editingVariant
          ? await core.setVariant(text, removeVariant ? '' : value)
          : await core.setSvReading(readingKey, value)
        if (!saved) {
          setSaveError(true)
          return
        }
        onChanged()
        setEntry(await core.lookup(text))
        setDraft(null)
      } catch {
        setSaveError(true)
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
        <div className="dict-original">{text}</div>
        {characterControls}
        <div className="dict-sv-pill">
          <span className="dict-sv-label">{t("Sino-Vietnamese")}</span>
          <span className="dict-sv-text">{currentSv === '' ? t("No reading") : (entry?.svReading ?? '…')}</span>
        </div>
        {currentSv !== undefined && !draft && (
          <div className="dict-sv-edit">
            <button className="btn" onClick={() => setDraft({ kind: 'variant', value: canonical })}>
              {canonical ? t("Variant of {0}…", canonical) : t("Add variant…")}
            </button>
            <button className="btn" title={t("Save the reading in the dictionary")}
              onClick={() => setDraft({ kind: 'reading', value: currentSv })}>
              {currentSv ? t("Edit reading…") : canonical ? t("Add reading for {0}…", canonical) : t("Add reading…")}
            </button>
          </div>
        )}
        {draft && (
          <form
            className="dict-sv-edit"
            onSubmit={(e) => {
              e.preventDefault()
              saveCharacter()
            }}
          >
            {editingVariant && <label htmlFor="variant-input">{t("Standard character for {0}", text)}</label>}
            <input
              id={editingVariant ? 'variant-input' : undefined}
              className="dict-input"
              aria-label={editingVariant ? undefined : t("Sino-Vietnamese dictionary reading")}
              value={draft.value}
              disabled={savingSv}
              onChange={(e) => {
                setDraft({ ...draft, value: e.target.value })
                setSaveError(false)
              }}
              autoFocus
            />
            <button className="btn btn-primary" disabled={savingSv || !valid}>
              {editingVariant ? t("Save variant") : t("Save reading")}
            </button>
            {editingVariant && canonical && (
              <button type="button" className="btn btn-danger-outline" disabled={savingSv}
                onClick={() => saveCharacter(true)}>{t("Remove variant")}</button>
            )}
            <button
              type="button"
              className="btn"
              disabled={savingSv}
              onClick={() => {
                setDraft(null)
                setSaveError(false)
              }}
            >
              {t("Cancel")}
            </button>
          </form>
        )}
        {draft && !editingVariant && /[ \t\r\n]/.test(value) && <div role="status">{t("Enter one syllable without spaces.")}</div>}
        {saveError && <div role="alert">{editingVariant ? t("Could not save the variant.") : t("Could not save the reading.")}</div>}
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
