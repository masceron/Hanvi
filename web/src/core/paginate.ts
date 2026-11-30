export const MIN_PAGE_LENGTH = 500
export const MAX_PAGE_LENGTH = 50_000
export const DEFAULT_PAGE_LENGTH = 5_000

export function normalizePageLength(value: number): number {
  if (!Number.isInteger(value) || value <= 0) return DEFAULT_PAGE_LENGTH
  return Math.min(MAX_PAGE_LENGTH, Math.max(MIN_PAGE_LENGTH, value))
}

export function paginate(text: string, minLength: number): string[] {
  if (!text) return []
  const pages: string[] = []
  let cursor = 0
  const length = text.length

  while (cursor < length) {
    const targetEnd = cursor + minLength

    if (targetEnd >= length) {
      pages.push(text.slice(cursor))
      break
    }

    const cutoff = text.indexOf('\n', targetEnd)
    if (cutoff === -1) {
      pages.push(text.slice(cursor))
      break
    } else {
      pages.push(text.slice(cursor, cutoff + 1))
      cursor = cutoff + 1
    }
  }

  return pages
}

export function pageStartOffset(pages: string[], index: number): number {
  let offset = 0
  for (let page = 0; page < index; page++) offset += pages[page].length
  return offset
}

export function pageContainingOffset(pages: string[], offset: number): number {
  let end = 0
  for (let page = 0; page < pages.length; page++) {
    end += pages[page].length
    if (offset < end) return page
  }
  return Math.max(0, pages.length - 1)
}

