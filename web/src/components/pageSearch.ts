import type { Paragraph, Token } from '../core/types'
import type { Role } from './editTarget'

const SPACE_BEFORE = { cn: 'cnSpace', sv: 'svSpace', vn: 'vnSpace' } as const

export function hasSpaceBefore(token: Token, role: Role): boolean {
  return token[SPACE_BEFORE[role]]
}

function literalPattern(query: string): RegExp | null {
  const literal = query.trim().replace(/[.*+?^${}()|[\]\\]/g, '\\$&')
  return literal ? new RegExp(literal, 'giu') : null
}

export function findSourceMatches(text: string, query: string): number[] {
  const pattern = literalPattern(query)
  return pattern ? Array.from(text.matchAll(pattern), (match) => match.index) : []
}

export function findPageMatches(paragraphs: Paragraph[], role: Role, query: string): Token[][] {
  const pattern = literalPattern(query)
  if (!pattern) return []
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
