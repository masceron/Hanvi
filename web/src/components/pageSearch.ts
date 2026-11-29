import type { Paragraph, Token } from '../core/types'
import type { Role } from './editTarget'

const SPACE_BEFORE = { cn: 'cnSpace', sv: 'svSpace', vn: 'vnSpace' } as const

export function hasSpaceBefore(token: Token, role: Role): boolean {
  return token[SPACE_BEFORE[role]]
}

export function findPageMatches(paragraphs: Paragraph[], role: Role, query: string): Token[][] {
  const literal = query.trim().replace(/[.*+?^${}()|[\]\\]/g, '\\$&')
  if (!literal) return []

  const pattern = new RegExp(literal, 'giu')
  const matches: Token[][] = []
  for (const paragraph of paragraphs) {
    let text = ''
    const spans: { token: Token; start: number; end: number }[] = []
    for (const token of paragraph) {
      const value = token[role]
      if (!value) continue
      if (hasSpaceBefore(token, role)) text += ' '
      const start = text.length
      text += value
      spans.push({ token, start, end: text.length })
    }

    let first = 0
    for (const match of text.matchAll(pattern)) {
      const end = match.index + match[0].length
      while (first < spans.length && spans[first].end <= match.index) first++
      const tokens: Token[] = []
      for (let i = first; i < spans.length && spans[i].start < end; i++) tokens.push(spans[i].token)
      matches.push(tokens)
    }
  }
  return matches
}
