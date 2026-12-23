import { sha256 } from './sha256'

const scope = 'https://www.googleapis.com/auth/drive.appdata'
const api = 'https://www.googleapis.com/drive/v3/files'
const uploadApi = 'https://www.googleapis.com/upload/drive/v3/files'
const fields = 'id,name,createdTime,sha256Checksum,appProperties,size'
// Older clients retire snapshot files on every publish. Give retained versions their own name.
const fileName = 'dict.version.db'
const previousName = 'dict.snapshot.db'
const legacyName = 'dict.db'
const archivePrefix = 'dict.archived.'
const archiveName = (id: string) => `${archivePrefix}${id}.db`
const versionLimit = 5
const timeout = 120_000
const sessionKey = 'hanvi-drive-web-session'
const accountKey = (clientId: string) => `hanvi-drive-web-account:${clientId}`

type OnProgress = (percent: number | null) => void

export const defaultDriveClientId = (import.meta.env?.VITE_GOOGLE_CLIENT_ID as string | undefined)?.trim() ?? ''

interface DriveAuthorization {
  token: string
  expiresAt: number
}

export function readDriveSession(clientId: string): DriveAuthorization | null {
  if (!clientId) return null
  try {
    const saved = JSON.parse(sessionStorage.getItem(sessionKey) ?? 'null') as
      (DriveAuthorization & { clientId: string }) | null
    if (saved?.clientId === clientId && typeof saved.token === 'string' && saved.token &&
        Number.isFinite(saved.expiresAt) && saved.expiresAt > Date.now()) {
      return { token: saved.token, expiresAt: saved.expiresAt }
    }
  } catch {
    // Browser storage can be unavailable.
  }
  return null
}

export function saveDriveSession(clientId: string, access: DriveAuthorization | null): void {
  try {
    if (access) sessionStorage.setItem(sessionKey, JSON.stringify({ clientId, ...access }))
    else sessionStorage.removeItem(sessionKey)
  } catch {
    // The current page can still sync with its in-memory token.
  }
}

export function readDriveAccountHint(clientId: string): string | undefined {
  try {
    return localStorage.getItem(accountKey(clientId)) || undefined
  } catch {
    return undefined
  }
}

export function saveDriveAccountHint(clientId: string, email: string | null): void {
  try {
    if (email) localStorage.setItem(accountKey(clientId), email)
    else localStorage.removeItem(accountKey(clientId))
  } catch {
    // Account hints are optional.
  }
}

export interface DriveFile {
  id: string
  name: string
  createdTime: string
  lineage: string
  parentId?: string
  sha256Checksum: string
  sqliteSha256: string
  size?: number
}

export interface DriveBaseline {
  file: { id: string; createdTime?: string; lineage?: string; sha256Checksum: string; sqliteSha256?: string }
  local: string
  olderVersion?: boolean
}

interface TokenResponse {
  access_token?: string
  expires_in: number
  scope?: string
  error?: string
}

interface TokenClient {
  requestAccessToken(options: { prompt: string }): void
}

interface GoogleOAuth {
  initTokenClient(config: {
    client_id: string
    scope: string
    include_granted_scopes: boolean
    login_hint?: string
    callback: (response: TokenResponse) => void
    error_callback: (error: { type: string }) => void
  }): TokenClient
}

const oauth = () => (window as Window & { google?: { accounts: { oauth2: GoogleOAuth } } }).google?.accounts.oauth2
let scriptLoad: Promise<void> | undefined

export function loadDriveAuthorization(): Promise<void> {
  if (oauth()) return Promise.resolve()
  return scriptLoad ??= new Promise<void>((resolve, reject) => {
    const script = document.createElement('script')
    script.src = 'https://accounts.google.com/gsi/client'
    script.onload = () => oauth() ? resolve() : reject(new Error('Google sign-in is unavailable.'))
    script.onerror = () => {
      script.remove()
      reject(new Error('Could not load Google sign-in.'))
    }
    document.head.append(script)
  }).catch((error: unknown) => {
    scriptLoad = undefined
    throw error
  })
}

export function authorizeDrive(clientId: string, prompt: '' | 'none' | 'select_account',
  account = readDriveAccountHint(clientId)): Promise<DriveAuthorization> {
  return new Promise((resolve, reject) => {
    const library = oauth()
    if (!library) throw new Error('Google sign-in is unavailable.')
    const client = library.initTokenClient({
      client_id: clientId,
      scope,
      include_granted_scopes: false,
      login_hint: prompt === 'select_account' ? undefined : account,
      callback: (response) => {
        const lifetime = Number(response.expires_in)
        if (response.error || !response.access_token || !response.scope?.split(' ').includes(scope) ||
          !Number.isFinite(lifetime) || lifetime <= 0) {
          reject(new Error('Google Drive access was not granted.'))
          return
        }
        resolve({ token: response.access_token, expiresAt: Date.now() + lifetime * 1000 })
      },
      error_callback: (error) => {
        reject(new Error(error.type === 'popup_closed' ? 'Google sign-in was canceled.' : 'Could not open Google sign-in.'))
      },
    })
    client.requestAccessToken({ prompt })
  })
}

export async function restoreDriveAuthorization(clientId: string, account: string): Promise<DriveAuthorization> {
  const failed = () => new Error('Could not reconnect to Google Drive automatically. Connect again.')
  const request = authorizeDrive(clientId, 'none', account).then(async (access) => {
    const email = await new GoogleDrive(access.token).accountEmail()
    // A login hint is only a hint. Check the account before allowing background sync.
    if (email?.toLowerCase() !== account.toLowerCase() || readDriveAccountHint(clientId) !== account) throw failed()
    return access
  })
  let timer: number | undefined
  try {
    return await Promise.race([request, new Promise<never>((_, reject) => {
      timer = window.setTimeout(() => reject(failed()), 10_000)
    })])
  } finally {
    window.clearTimeout(timer)
  }
}

export class DriveRequestError extends Error {
  readonly status: number

  constructor(status: number) {
    super(status === 401 ? 'Reconnect Google Drive.' : `Google Drive request failed (HTTP ${status}).`)
    this.status = status
  }
}

interface DriveMetadata {
  id: string
  name: string
  createdTime: string
  sha256Checksum: string
  appProperties?: { hanviZstdSha256?: string; hanviSqliteSha256?: string; hanviLineage?: string; hanviParent?: string }
  size?: string
}

export interface NovelDriveFile {
  id: string
  name: string
  description?: string
  modifiedTime: string
  sha256Checksum: string
  size: string
  appProperties?: { hanviDevice?: string }
}

const novelFields = 'id,name,description,modifiedTime,sha256Checksum,size,appProperties'

function driveFile(value: DriveMetadata): DriveFile | undefined {
  if (!value?.id || ![fileName, previousName, legacyName, archiveName(value.id)].includes(value.name)) return undefined
  const checksum = /^[0-9a-f]{64}$/i.test(value.sha256Checksum) ? value.sha256Checksum.toLowerCase() : ''
  const { hanviZstdSha256, hanviSqliteSha256 } = value.appProperties ?? {}
  const sqlite = checksum && hanviZstdSha256 === checksum && hanviSqliteSha256 && /^[0-9a-f]{64}$/.test(hanviSqliteSha256)
    ? hanviSqliteSha256 : ''
  const size = Number(value.size)
  return { id: value.id, name: value.name, createdTime: value.createdTime || '',
    lineage: value.appProperties?.hanviLineage || value.id, parentId: value.appProperties?.hanviParent,
    sha256Checksum: checksum, sqliteSha256: sqlite, size: Number.isSafeInteger(size) && size > 0 ? size : undefined }
}

export function sameDriveFile(a: DriveFile | null, b: DriveFile | null): boolean {
  return a?.id === b?.id && a?.name === b?.name && a?.sha256Checksum === b?.sha256Checksum &&
    a?.sqliteSha256 === b?.sqliteSha256 && a?.lineage === b?.lineage && a?.parentId === b?.parentId
}

export class GoogleDrive {
  private readonly token: string

  constructor(token: string) {
    this.token = token
  }

  private async request(url: string, init: RequestInit = {}): Promise<Response> {
    const headers = new Headers(init.headers)
    headers.set('Authorization', `Bearer ${this.token}`)
    const response = await fetch(url, { ...init, headers, cache: 'no-store', redirect: 'error',
      signal: AbortSignal.timeout(timeout) })
    if (!response.ok) throw new DriveRequestError(response.status)
    return response
  }

  async accountEmail(): Promise<string | null> {
    const response = await this.request('https://www.googleapis.com/drive/v3/about?fields=user(emailAddress)')
    const { user } = await response.json() as { user?: { emailAddress?: string } }
    return user?.emailAddress || null
  }

  async novelFiles(): Promise<NovelDriveFile[]> {
    const query = new URLSearchParams({ spaces: 'appDataFolder',
      q: "name contains 'hanvi.novel.v1.' and trashed = false",
      fields: `nextPageToken,incompleteSearch,files(${novelFields})`, pageSize: '100' })
    const files = new Map<string, NovelDriveFile>()
    let pageToken: string | undefined
    do {
      const page = await (await this.request(`${api}?${query}`)).json() as {
        files?: NovelDriveFile[]; nextPageToken?: string; incompleteSearch?: boolean
      }
      if (page.incompleteSearch || !Array.isArray(page.files)) throw new Error('Google Drive returned an invalid file list.')
      for (const file of page.files) if (file.id && file.name) files.set(file.id, file)
      pageToken = page.nextPageToken
      if (pageToken) query.set('pageToken', pageToken)
    } while (pageToken)
    return [...files.values()].sort((a, b) => b.modifiedTime?.localeCompare(a.modifiedTime) || a.id.localeCompare(b.id))
  }

  async readNovelFile(file: NovelDriveFile, limit: number): Promise<Uint8Array<ArrayBuffer>> {
    const size = Number(file.size)
    if (!(size > 0 && size <= limit)) throw new Error('Invalid novel file on Drive.')
    const response = await this.request(`${api}/${encodeURIComponent(file.id)}?alt=media`)
    const bytes = new Uint8Array(await response.arrayBuffer())
    if (bytes.length !== size || await sha256(bytes) !== file.sha256Checksum) throw new Error('Invalid novel file on Drive.')
    return bytes
  }

  async writeNovelFile(name: string, description: string, bytes: Uint8Array<ArrayBuffer>, existing?: NovelDriveFile,
    deviceLabel?: string) {
    const checksum = await sha256(bytes)
    if (existing?.sha256Checksum === checksum && existing.appProperties?.hanviDevice === deviceLabel) return
    const query = new URLSearchParams({ uploadType: 'resumable', fields: novelFields })
    const target = existing ? `${uploadApi}/${encodeURIComponent(existing.id)}` : uploadApi
    const reply = await this.request(`${target}?${query}`, {
      method: existing ? 'PATCH' : 'POST', headers: {
        'Content-Type': 'application/json', 'X-Upload-Content-Type': 'application/octet-stream',
        'X-Upload-Content-Length': String(bytes.length),
      },
      body: JSON.stringify({ name, description, ...(!existing && { parents: ['appDataFolder'] }),
        ...(deviceLabel && { appProperties: { hanviDevice: deviceLabel } }),
      }),
    })
    const location = reply.headers.get('Location')
    const url = location && new URL(location)
    if (!url || url.protocol !== 'https:' || !url.hostname.endsWith('.googleapis.com') || url.username || url.password) {
      throw new Error('Google Drive did not provide an upload URL.')
    }
    const saved = await this.upload(url, bytes)
    if (saved.name !== name || saved.sha256Checksum !== checksum) throw new Error('Invalid novel file on Drive.')
  }

  async deleteNovelFile(file: NovelDriveFile) {
    try {
      await this.request(`${api}/${encodeURIComponent(file.id)}`, { method: 'DELETE' })
    } catch (error) {
      if (!(error instanceof DriveRequestError) || error.status !== 404) throw error
    }
  }

  async find(): Promise<DriveFile[]> {
    const query = new URLSearchParams({
      spaces: 'appDataFolder',
      q: `(name = '${fileName}' or name = '${previousName}' or name = '${legacyName}' or name contains '${archivePrefix}') and trashed = false`,
      fields: `nextPageToken,incompleteSearch,files(${fields})`,
      pageSize: '100',
    })
    const found = new Map<string, DriveFile>()
    let pageToken: string | undefined
    do {
      const response = await this.request(`${api}?${query}`)
      const page = await response.json() as { files?: DriveMetadata[]; nextPageToken?: string; incompleteSearch?: boolean }
      if (page.incompleteSearch || !Array.isArray(page.files)) throw new Error('Google Drive returned an invalid file list.')
      for (const value of page.files) {
        const file = driveFile(value)
        if (file) found.set(file.id, file)
      }
      pageToken = page.nextPageToken
      if (pageToken) query.set('pageToken', pageToken)
    } while (pageToken)
    const time = (file: DriveFile) => Date.parse(file.createdTime) || 0
    return [...found.values()].sort((a, b) => time(b) - time(a) || (a.id < b.id ? -1 : Number(a.id > b.id)))
  }

  async deleteVersion(file: DriveFile) {
    const url = `${api}/${encodeURIComponent(file.id)}`
    try {
      const current = driveFile(await (await this.request(`${url}?fields=${fields}`)).json() as DriveMetadata)
      if (!current || !sameDriveFile(current, file)) {
        throw new Error('The Drive copy changed. Check again.')
      }
      await this.request(url, { method: 'DELETE' })
    } catch (error) {
      if (!(error instanceof DriveRequestError) || error.status !== 404) throw error
    }
  }

  async download(file: DriveFile, onProgress?: OnProgress): Promise<Uint8Array<ArrayBuffer>> {
    const size = file.size
    onProgress?.(size ? 0 : null)
    const response = await this.request(`${api}/${encodeURIComponent(file.id)}?alt=media`)
    let body = response
    if (response.body && onProgress && size) {
      let received = 0
      const stream = response.body.pipeThrough(new TransformStream<Uint8Array, Uint8Array>({
        transform(chunk, controller) {
          received += chunk.byteLength
          onProgress(received <= size ? Math.floor(100 * received / size) : null)
          controller.enqueue(chunk)
        },
      }))
      body = new Response(stream)
    }
    const bytes = new Uint8Array(await body.arrayBuffer())
    if (await sha256(bytes) !== file.sha256Checksum) {
      throw new Error('The Drive copy changed during the download. Check again.')
    }
    return bytes
  }

  private upload(url: URL, bytes: Uint8Array<ArrayBuffer>, onProgress?: OnProgress): Promise<DriveMetadata> {
    return new Promise((resolve, reject) => {
      const request = new XMLHttpRequest()
      if (onProgress) {
        request.upload.onprogress = ({ loaded }) => onProgress(Math.min(100, Math.floor(100 * loaded / bytes.byteLength)))
      }
      request.open('PUT', url.href)
      request.setRequestHeader('Authorization', `Bearer ${this.token}`)
      request.setRequestHeader('Content-Type', 'application/octet-stream')
      request.responseType = 'json'
      request.timeout = timeout
      request.onload = () => {
        if (request.responseURL !== url.href) reject(new Error('Google Drive returned an unexpected upload response.'))
        else if (request.status < 200 || request.status >= 300) reject(new DriveRequestError(request.status))
        else resolve(request.response as DriveMetadata)
      }
      request.onerror = () => reject(new Error('Could not reach Google Drive. Check your connection.'))
      request.ontimeout = () => reject(new Error('The Google Drive upload timed out.'))
      request.onabort = () => reject(new Error('The Google Drive upload was interrupted.'))
      onProgress?.(0)
      request.send(bytes)
    })
  }

  async publish({ bytes, sqliteSha256 }: { bytes: Uint8Array<ArrayBuffer>; sqliteSha256: string },
                expected: DriveFile | null, parentId: string | undefined, onProgress?: OnProgress) {
    const hash = await sha256(bytes)
    const current = await this.find()
    if (!sameDriveFile(current[0] ?? null, expected)) {
      throw new Error('The Drive copy changed. Check again.')
    }
    const query = new URLSearchParams({ uploadType: 'resumable', fields })
    const start = await this.request(`${uploadApi}?${query}`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', 'X-Upload-Content-Type': 'application/octet-stream',
        'X-Upload-Content-Length': String(bytes.byteLength) },
      body: JSON.stringify({
        name: fileName, parents: ['appDataFolder'],
        appProperties: { hanviZstdSha256: hash, hanviSqliteSha256: sqliteSha256,
          hanviLineage: expected?.lineage ?? crypto.randomUUID(), ...(parentId ? { hanviParent: parentId } : {}) },
      }),
    })
    const session = start.headers.get('Location')
    const url = session && new URL(session)
    if (!url || url.protocol !== 'https:' || !url.hostname.endsWith('.googleapis.com')) {
      throw new Error('Google Drive did not provide an upload URL.')
    }
    const file = driveFile(await this.upload(url, bytes, onProgress))
    if (!file || file.name !== fileName || file.sha256Checksum !== hash || file.sqliteSha256 !== sqliteSha256 ||
        current.some((entry) => entry.id === file.id)) {
      throw new Error('Could not verify the uploaded dictionary. Check Drive again.')
    }
    let cleanupPending = false
    try {
      const latest = await this.find()
      const kept = latest.slice(0, versionLimit)
      const expired = latest.slice(versionLimit)
      // Only remove versions reviewed before upload after Drive lists the new copy among the retained versions.
      if (expired.length && kept.some((entry) => sameDriveFile(entry, file))) {
        for (const entry of expired.reverse()) {
          if (current.some((previous) => sameDriveFile(previous, entry))) await this.deleteVersion(entry)
          else cleanupPending = true
        }
      } else {
        cleanupPending = expired.length > 0
      }
    } catch {
      cleanupPending = true
    }
    return { file, cleanupPending }
  }
}
