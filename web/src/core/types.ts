import type { ChapterMarker } from '../chapterMarkers'

// Shapes produced by web/wasm/bindings.cpp; embind types them as `any`.

export interface Token {
  id: number
  // UTF-16 offset of cn in the document's (normalized) text.
  offset: number
  cn: string
  sv: string
  vn: string
  // Whether a space goes before the token's text in each language's layout.
  cnSpace: boolean
  svSpace: boolean
  vnSpace: boolean
  isRule: boolean
  // vn is a translation picked for this occurrence only.
  overridden: boolean
  rule?: Rule
}

// A translation picked for one occurrence of a word (core's TokenOverride): it applies while a
// token still starts at `offset` in the document's text and reads `cn`.
export interface TokenOverride {
  offset: number
  cn: string
  vn: string
}

export interface Rule {
  originalStart: string
  originalEnd: string
  translationStart: string
  translationEnd: string
}

export type Paragraph = Token[]

export interface NameSet {
  id: number
  title: string
}

// core's Priority enum.
export const Priority = { Phrase: 1, Name: 2 } as const
export type Priority = (typeof Priority)[keyof typeof Priority]

// Nameset id that means the global dictionary.
export const GLOBAL = -1

export interface Entry {
  original: string
  translated: string
}

// An edit in core's history (core/history.h): one key's value before and after, null when absent.
export interface HistoryAction {
  id: number
  time: number // Unix seconds
  kind: 'name' | 'phrase' | 'variant' | 'svReading'
  setId: number
  original: string
  before: string | null
  after: string | null
  change: 'add' | 'delete' | 'edit' | 'reorder' | 'addMeaning' | 'removeMeaning'
  // The meaning added or removed.
  meaning: string
  state: UndoState
  // The latest action that changed the key again, for 'changedLater'.
  changedBy: number
}

export type UndoState = 'undoable' | 'undone' | 'changedLater' | 'changedOutside' | 'nameSetDeleted' | 'writeFailed'

// What the dictionary popup shows for a key.
export interface Lookup {
  svReading: string
  // Present only for a single Chinese character, and empty when its reading is missing.
  svCharacterReading?: string
  // Empty for a character without a variant mapping.
  variantOf?: string
  name: string | null
  // Whether `name` comes from the active nameset rather than the global names.
  nameFromNameSet: boolean
  phrases: string[]
}

export type ReadingScroll = Partial<Record<'cn' | 'sv' | 'vn', number>>

export interface DocumentState {
  // Shown in the browser tab; empty for text typed or pasted into the source box.
  title: string
  // True when loaded from an input file (e.g. Ctrl+O), false for pasted or shared text.
  fromFile: boolean
  // The whole text, normalized (simplified, canonical punctuation) when it was loaded; token and
  // override offsets refer to it.
  text: string
  // Consecutive slices of text.
  pages: string[]
  currentPage: number
  initialScroll: ReadingScroll
  initialSourceOffset?: number
  pageLength: number
  nameSetId: number
  chapters: ChapterMarker[]
  document: Paragraph[] | null
}
