export interface ChapterMarker {
  offset: number
  title: string
}

const keyOf = (fingerprint: string) => `hanvi.chapterMarkers.${fingerprint}`

function readMarkers(fingerprint: string): ChapterMarker[] {
  const entries: ChapterMarker[] = JSON.parse(localStorage.getItem(keyOf(fingerprint)) ?? '[]')
  return Array.isArray(entries) ? entries
    .filter((entry) => Number.isSafeInteger(entry?.offset) && entry.offset >= 0 &&
      typeof entry.title === 'string' && entry.title.trim())
    .sort((a, b) => a.offset - b.offset) : []
}

export function loadChapterMarkers(fingerprint: string): ChapterMarker[] {
  try {
    return readMarkers(fingerprint)
  } catch {
    return []
  }
}

export function editChapterMarker(
  markers: ChapterMarker[], offset: number, title: string | null, fingerprint?: string,
): ChapterMarker[] {
  const updated = (fingerprint ? readMarkers(fingerprint) : markers).filter((marker) => marker.offset !== offset)
  if (title !== null) updated.push({ offset, title })
  updated.sort((a, b) => a.offset - b.offset)
  if (fingerprint) {
    const key = keyOf(fingerprint)
    if (updated.length) localStorage.setItem(key, JSON.stringify(updated))
    else localStorage.removeItem(key)
  }
  return updated
}
