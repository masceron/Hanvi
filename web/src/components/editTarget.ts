import type { Paragraph, Rule, Token } from '../core/types'

export type Role = 'cn' | 'sv' | 'vn'

// Whole-token selections carry their original boundaries for occurrence picks.
export type EditTarget = { kind: 'text'; text: string; tokens?: Token[] } | { kind: 'rule'; rule: Rule; text: string }

// The token a TokenView span shows: the paragraph's index is on its <p>, the token's on the span.
export function tokenOfSpan(span: HTMLElement, paragraphs: Paragraph[]): Token {
  return paragraphs[Number(span.parentElement!.dataset.p)][Number(span.dataset.t)]
}

// What a right-click in a pane edits, as on the desktop: with text selected in that pane, a rule
// among the selected tokens, else the Chinese the selection covers; otherwise the clicked token.
export function editTarget(
  canvas: HTMLElement,
  paragraphs: Paragraph[],
  role: Role,
  clicked: Token | null,
): EditTarget | null {
  const selection = window.getSelection()
  if (selection && !selection.isCollapsed && selection.rangeCount > 0) {
    const range = selection.getRangeAt(0)
    if (canvas.contains(range.commonAncestorContainer)) {
      const pieces = selectedPieces(canvas, paragraphs, range)
      const rule = pieces.find((piece) => piece.token.rule)?.token.rule
      const parts = pieces.map((piece) => chineseOf(piece, role))
      const text = parts.join('')
      if (rule) return { kind: 'rule', rule, text }
      if (text) {
        const wholeTokens = pieces.every((piece, i) => piece.token.cn === parts[i])
        return { kind: 'text', text, tokens: wholeTokens ? pieces.map((piece) => piece.token) : undefined }
      }
    }
  }

  return clicked ? editTargetOfTokens([clicked]) : null
}

// What whole tokens edit (a tapped selection, a clicked token): a rule among them, else their
// Chinese.
export function editTargetOfTokens(tokens: Token[]): EditTarget | null {
  const rule = tokens.find((t) => t.rule)?.rule
  const text = tokens.map((t) => t.cn).join('')
  if (!text) return null
  if (rule) return { kind: 'rule', rule, text }
  return { kind: 'text', text, tokens }
}

interface Piece {
  token: Token
  // Selected part of the token's text in this pane.
  start: number
  end: number
}

function selectedPieces(canvas: HTMLElement, paragraphs: Paragraph[], range: Range): Piece[] {
  const pieces: Piece[] = []
  for (const span of canvas.querySelectorAll<HTMLElement>('[data-tid]')) {
    if (!range.intersectsNode(span)) continue
    const textNode = span.firstChild
    const length = span.textContent?.length ?? 0
    const start = range.startContainer === textNode ? range.startOffset : 0
    const end = range.endContainer === textNode ? range.endOffset : length
    if (end > start) {
      pieces.push({ token: tokenOfSpan(span, paragraphs), start, end })
    }
  }
  return pieces
}

function chineseOf({ token, start, end }: Piece, role: Role): string {
  if (role === 'cn') return token.cn.slice(start, end)
  if (role === 'sv') {
    // One Hán Việt syllable per character: keep the characters whose syllables are selected.
    const words = token.sv.split(' ')
    const characters = Array.from(token.cn)
    if (words.length === characters.length) {
      let text = ''
      let offset = 0
      words.forEach((word, i) => {
        if (offset + word.length > start && offset < end) text += characters[i]
        offset += word.length + 1
      })
      return text
    }
  }
  return token.cn
}
