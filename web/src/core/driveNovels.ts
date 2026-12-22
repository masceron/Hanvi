import { transfer } from 'comlink'
import type { ChapterMarker } from '../chapterMarkers'
import type { TokenOverride } from './types'
import type { GoogleDrive, NovelDriveFile } from './drive'
import { core } from './client'
import { sha256 } from './sha256'

const prefix = 'hanvi.novel.v1.'
const textName = (fingerprint: string) => `${prefix}text.${fingerprint}.txt.zst`
const stateName = (fingerprint: string, device: string) => `${prefix}state.${fingerprint}.${device}.json`
const readingName = /^hanvi\.novel\.v1\.state\.([a-f0-9]{64})\.([a-f0-9-]{36})\.json$/
const textLimit = 32 * 1024 * 1024
// ZSTD_compressBound for the 32 MiB text limit.
const compressedTextLimit = textLimit + textLimit / 256
const stateLimit = 2 * 1024 * 1024
const deviceKey = 'hanvi.driveNovelDevice'
const publishedKey = 'hanvi.drivePublishedNovels'

function readPublishedNovels(): string[] {
  try {
    const saved: unknown = JSON.parse(localStorage.getItem(publishedKey) ?? '[]')
    return Array.isArray(saved) ? saved.filter((fingerprint) => typeof fingerprint === 'string') : []
  } catch {
    return []
  }
}

function browserDeviceLabel() {
  const { userAgent, maxTouchPoints } = navigator
  const browsers = [
    [/\bEdg(?:A|iOS)?\//, 'Edge'],
    [/\b(?:OPR|OPiOS)\//, 'Opera'],
    [/\bSamsungBrowser\//, 'Samsung Internet'],
    [/\b(?:Firefox|FxiOS)\//, 'Firefox'],
    [/\b(?:Chrome|CriOS)\//, 'Chrome'],
    [/\bVersion\/.*\bSafari\//, 'Safari'],
  ] as const
  const platforms = [
    [/\bAndroid\b/, 'Android'],
    [/\biPhone\b/, 'iPhone'],
    [/\biPad\b/, 'iPad'],
    [/\bCrOS\b/, 'ChromeOS'],
    [/\bWindows\b/, 'Windows'],
    [/\bMacintosh\b/, maxTouchPoints > 1 ? 'iPad' : 'macOS'],
    [/\bLinux\b/, 'Linux'],
  ] as const
  const browser = browsers.find(([pattern]) => pattern.test(userAgent))?.[1]
  const platform = platforms.find(([pattern]) => pattern.test(userAgent))?.[1]
  return platform ? `${browser ?? 'Web'} on ${platform}` : browser ?? 'Hanvi Web'
}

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

export function cloudNovelDeviceLabel(copy: CloudNovel, novels: CloudNovel[]) {
  const label = copy.state.appProperties?.hanviDevice?.trim()
  if (!label) return ''
  const ambiguous = novels.some((other) => other.fingerprint === copy.fingerprint && other.device !== copy.device &&
    other.state.appProperties?.hanviDevice?.trim() === label)
  return ambiguous ? `${label} (${copy.device.slice(0, 8)})` : label
}

function findText(files: NovelDriveFile[], fingerprint: string) {
  const name = textName(fingerprint)
  return files.find((file) => file.name === name && /^[a-f0-9]{64}$/.test(file.sha256Checksum) &&
    Number(file.size) > 0 && Number(file.size) <= compressedTextLimit)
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

export async function publishNovels(drive: GoogleDrive, novels: AsyncIterable<NovelReadingState & { text: string }>, automatic = false) {
  let device = localStorage.getItem(deviceKey)
  if (!device || !/^[a-f0-9-]{36}$/.test(device)) {
    device = crypto.randomUUID()
    localStorage.setItem(deviceKey, device)
  }
  const files = await drive.novelFiles()
  const published = new Set<string>()
  let known = readPublishedNovels()
  const deviceLabel = browserDeviceLabel()
  for await (const { text, ...state } of novels) {
    const bytes = new TextEncoder().encode(text)
    const reading = new TextEncoder().encode(JSON.stringify(state))
    if (!bytes.length || bytes.length > textLimit || reading.length > stateLimit) continue
    const fingerprint = await sha256(bytes)
    if (published.has(fingerprint)) continue
    const metadataName = stateName(fingerprint, device)
    const remoteText = findText(files, fingerprint)
    // A manual sync can restore a novel after it was deleted from Drive.
    if (automatic && !remoteText && known.includes(fingerprint)) continue
    const packedText = remoteText ? null
      : await core.compressDriveNovel(transfer(bytes, [bytes.buffer]), textLimit)
    await drive.writeNovelFile(metadataName, state.title.replace(/\s+/g, ' ').slice(0, 256), reading,
      files.find((file) => file.name === metadataName), deviceLabel)
    // The list only shows complete pairs. A failed first upload leaves a small retryable state file.
    if (packedText) await drive.writeNovelFile(textName(fingerprint), '', packedText)
    published.add(fingerprint)
    if (!known.includes(fingerprint)) {
      known = [fingerprint, ...known].slice(0, 100)
      localStorage.setItem(publishedKey, JSON.stringify(known))
    }
  }
  return published.size
}

export async function readCloudNovelText(drive: GoogleDrive, copy: CloudNovel) {
  const compressed = await drive.readNovelFile(copy.text, compressedTextLimit)
  const bytes = await core.decompressDriveNovel(transfer(compressed, [compressed.buffer]), textLimit)
  if (await sha256(bytes) !== copy.fingerprint) throw new Error('Invalid novel file on Drive.')
  const text = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(bytes)
  if (!text.trim()) throw new Error('Invalid novel file on Drive.')
  return text
}

export async function readCloudNovel(drive: GoogleDrive, copy: CloudNovel) {
  const decoder = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true })
  const state = JSON.parse(decoder.decode(await drive.readNovelFile(copy.state, stateLimit))) as Partial<NovelReadingState>
  if (!state || typeof state.title !== 'string' || !state.title.trim() || !Array.isArray(state.chapters) || !Array.isArray(state.overrides)) {
    throw new Error('Invalid novel file on Drive.')
  }
  const text = await readCloudNovelText(drive, copy)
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
