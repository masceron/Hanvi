import { useEffect, useState } from 'react'
import type { Token } from './core/types'
import type { Role } from './components/editTarget'

export interface FlatToken {
  pIdx: number
  tIdx: number
  token: Token
}

export interface TokenSelection {
  startIndex: number
  endIndex: number
  // UTF-16 offsets within the first and last tokens. Omitted edges select the whole token.
  startOffset?: number
  endOffset?: number
  anchorIndex: number
  activeRole: Role
}

export function selectedChinese(tokens: FlatToken[], selection: TokenSelection): string {
  const { startIndex, endIndex, startOffset, endOffset } = selection
  return tokens.slice(startIndex, endIndex + 1).map(({ token }, index) =>
    token.cn.slice(index === 0 ? startOffset : undefined, startIndex + index === endIndex ? endOffset : undefined)
  ).join('')
}

// The initial tap selects a word. Each arrow adds one source code point, even inside a word.
export function expandSelection(tokens: FlatToken[], selection: TokenSelection, step: -1 | 1): TokenSelection | null {
  const { startIndex, endIndex, startOffset, endOffset } = selection
  if (step === -1) {
    const index = startOffset === undefined ? startIndex - 1 : startIndex
    const text = tokens[index]?.token.cn
    if (!text) return null
    const end = startOffset ?? text.length
    const last = Array.from(text.slice(0, end)).at(-1)!
    const start = end - last.length
    return { ...selection, startIndex: index, startOffset: start || undefined }
  }
  const index = endOffset === undefined ? endIndex + 1 : endIndex
  const text = tokens[index]?.token.cn
  if (!text) return null
  const start = endOffset ?? 0
  const end = start + String.fromCodePoint(text.codePointAt(start)!).length
  return { ...selection, endIndex: index, endOffset: end === text.length ? undefined : end }
}

export function isMobileBrowser(): boolean {
  if (typeof window === 'undefined') return false

  // Query parameter override for debugging and manual testing on desktop:
  // e.g., http://localhost:5173/?mobile=1
  if (new URLSearchParams(window.location.search).get('mobile') === '1') return true

  // Modern Client Hints if supported by the browser
  // @ts-expect-error navigator.userAgentData is experimental
  if (navigator.userAgentData?.mobile) return true

  const ua = navigator.userAgent || ''
  // Common mobile User-Agent patterns
  if (/Android|webOS|iPhone|iPad|iPod|BlackBerry|IEMobile|Opera Mini/i.test(ua)) return true

  // iPadOS on Safari reports as Macintosh with multi-touch
  if (/Macintosh/i.test(ua) && navigator.maxTouchPoints > 1) return true

  // Coarse pointer with touch device
  if (typeof window.matchMedia === 'function') {
    if (window.matchMedia('(pointer: coarse)').matches && navigator.maxTouchPoints > 0) {
      return true
    }
  }

  return false
}

export function useIsMobileBrowser(): boolean {
  const [isMobile, setIsMobile] = useState(isMobileBrowser)

  useEffect(() => {
    function handleResize() {
      setIsMobile(isMobileBrowser())
    }
    window.addEventListener('resize', handleResize)
    return () => window.removeEventListener('resize', handleResize)
  }, [])

  return isMobile
}
