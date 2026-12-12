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

export function copyChapterMarkers(previous: string, fingerprint: string, textLength: number) {
  const key = keyOf(fingerprint)
  if (localStorage.getItem(key) !== null) return
  const markers = loadChapterMarkers(previous).filter((marker) => marker.offset < textLength)
  if (markers.length) localStorage.setItem(key, JSON.stringify(markers))
}

export function mergeChapterMarkers(fingerprint: string, additions: ChapterMarker[]) {
  const markers = new Map(additions.map((marker) => [marker.offset, marker]))
  for (const marker of loadChapterMarkers(fingerprint)) markers.set(marker.offset, marker)
  localStorage.setItem(keyOf(fingerprint), JSON.stringify([...markers.values()]))
}

export function editChapterMarker(
  markers: ChapterMarker[], offset: number, title: string | null, fingerprint?: string,
): ChapterMarker[] {
  const updated = (fingerprint ? readMarkers(fingerprint) : markers).filter((marker) => marker.offset !== offset)
  if (title !== null) updated.push({ offset, title })
  updated.sort((a, b) => a.offset - b.offset)
  if (fingerprint) {
    // A version whose marks were cleared should not inherit old marks again.
    localStorage.setItem(keyOf(fingerprint), JSON.stringify(updated))
  }
  return updated
}
