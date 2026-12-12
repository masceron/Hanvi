import { transfer } from 'comlink'
import type { ChapterMarker } from '../chapterMarkers'
import type { TokenOverride } from './types'
import type { GoogleDrive, NovelDriveFile } from './drive'
import { core } from './client'
import { sha256 } from './sha256'

const prefix = 'hanvi.novel.v1.'
const textName = (fingerprint: string) => `${prefix}text.${fingerprint}.txt.zst`
const stateName = (fingerprint: string, device: string) => `${prefix}state.${fingerprint}.${device}.json.zst`
const readingName = /^hanvi\.novel\.v1\.state\.([a-f0-9]{64})\.([a-f0-9-]{36})\.json\.zst$/
const textLimit = 32 * 1024 * 1024
const stateLimit = 2 * 1024 * 1024
const deviceKey = 'hanvi.driveNovelDevice'

// ZSTD_compressBound for the two payload limits (both exceed 128 KiB).
const compressedLimit = (limit: number) => limit + limit / 256

export interface NovelReadingState {
  title: string
  offset: number
  pageLength: number
  nameset: string
  overrides: TokenOverride[]
  chapters: ChapterMarker[]
}

export interface CloudNovel {
  fingerprint: string
  device: string
  text: NovelDriveFile
  state: NovelDriveFile
}

function findText(files: NovelDriveFile[], fingerprint: string) {
  const name = textName(fingerprint)
  return files.find((file) => file.name === name && /^[a-f0-9]{64}$/.test(file.sha256Checksum) &&
    Number(file.size) > 0 && Number(file.size) <= compressedLimit(textLimit))
}

export function listCloudNovels(files: NovelDriveFile[]): CloudNovel[] {
  const copies = new Map<string, CloudNovel>()
  for (const state of files) {
    const match = readingName.exec(state.name)
    if (!match || copies.has(state.name)) continue
    const [, fingerprint, device] = match
    const text = findText(files, fingerprint)
    if (text) copies.set(state.name, { fingerprint, device, text, state })
  }
  return [...copies.values()]
}

export async function publishNovels(drive: GoogleDrive, novels: AsyncIterable<NovelReadingState & { text: string }>) {
  let device = localStorage.getItem(deviceKey)
  if (!device || !/^[a-f0-9-]{36}$/.test(device)) {
    device = crypto.randomUUID()
    localStorage.setItem(deviceKey, device)
  }
  const files = await drive.novelFiles()
  const published = new Set<string>()
  for await (const { text, ...state } of novels) {
    const bytes = new TextEncoder().encode(text)
    const reading = new TextEncoder().encode(JSON.stringify(state))
    if (!bytes.length || bytes.length > textLimit || reading.length > stateLimit) continue
    const fingerprint = await sha256(bytes)
    if (published.has(fingerprint)) continue
    const metadataName = stateName(fingerprint, device)
    const packedReading = await core.compressDriveNovel(transfer(reading, [reading.buffer]), stateLimit)
    const packedText = findText(files, fingerprint) ? null
      : await core.compressDriveNovel(transfer(bytes, [bytes.buffer]), textLimit)
    await drive.writeNovelFile(metadataName, state.title.replace(/\s+/g, ' ').slice(0, 256), packedReading,
      files.find((file) => file.name === metadataName))
    // The list only shows complete pairs. A failed first upload leaves a small retryable state file.
    if (packedText) await drive.writeNovelFile(textName(fingerprint), '', packedText)
    published.add(fingerprint)
  }
  return published.size
}

export async function readCloudNovel(drive: GoogleDrive, copy: CloudNovel) {
  const unpack = async (file: NovelDriveFile, limit: number) => {
    const bytes = await drive.readNovelFile(file, compressedLimit(limit))
    return core.decompressDriveNovel(transfer(bytes, [bytes.buffer]), limit)
  }
  const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true })
  const state = JSON.parse(decoder.decode(await unpack(copy.state, stateLimit))) as Partial<NovelReadingState>
  if (!state || typeof state.title !== 'string' || !state.title.trim() || !Array.isArray(state.chapters) || !Array.isArray(state.overrides)) {
    throw new Error('Invalid novel file on Drive.')
  }
  const bytes = await unpack(copy.text, textLimit)
  if (await sha256(bytes) !== copy.fingerprint) throw new Error('Invalid novel file on Drive.')
  const text = decoder.decode(bytes)
  if (!text.trim()) throw new Error('Invalid novel file on Drive.')
  const fits = (offset: number) => Number.isSafeInteger(offset) && offset >= 0 && offset < text.length
  return { text, reading: {
    title: state.title.trim().slice(0, 256), offset: fits(state.offset ?? -1) ? state.offset! : 0,
    pageLength: state.pageLength ?? 0, nameset: typeof state.nameset === 'string' ? state.nameset : '',
    chapters: state.chapters.filter((entry) => entry && fits(entry.offset) && typeof entry.title === 'string' && entry.title.trim()),
    overrides: state.overrides.filter((entry) => entry && fits(entry.offset) && typeof entry.cn === 'string' && entry.cn &&
      typeof entry.vn === 'string' && text.startsWith(entry.cn, entry.offset)),
  } }
}

export async function deleteCloudNovel(drive: GoogleDrive, fingerprint: string) {
  if (!/^[a-f0-9]{64}$/.test(fingerprint)) throw new Error('Invalid novel file on Drive.')
  const files = await drive.novelFiles()
  for (const file of files) {
    if (readingName.exec(file.name)?.[1] === fingerprint) await drive.deleteNovelFile(file)
  }
  for (const file of files) if (file.name === textName(fingerprint)) await drive.deleteNovelFile(file)
}
