import { sha256 } from './sha256'

const scope = 'https://www.googleapis.com/auth/drive.appdata'
const api = 'https://www.googleapis.com/drive/v3/files'
const uploadApi = 'https://www.googleapis.com/upload/drive/v3/files'
const fields = 'id,sha256Checksum,appProperties,size'
const fileName = 'dict.db'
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
  sha256Checksum: string
  sqliteSha256: string
  size?: number
}

export interface DriveBaseline {
  file: { id: string; sha256Checksum: string; sqliteSha256?: string }
  local: string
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

export function authorizeDrive(clientId: string, chooseAccount: boolean): Promise<DriveAuthorization> {
  return new Promise((resolve, reject) => {
    const library = oauth()
    if (!library) throw new Error('Google sign-in is unavailable.')
    const client = library.initTokenClient({
      client_id: clientId,
      scope,
      include_granted_scopes: false,
      login_hint: chooseAccount ? undefined : readDriveAccountHint(clientId),
      callback: (response) => {
        if (response.error || !response.access_token || !response.scope?.split(' ').includes(scope)) {
          reject(new Error('Google Drive access was not granted.'))
          return
        }
        resolve({ token: response.access_token, expiresAt: Date.now() + response.expires_in * 1000 })
      },
      error_callback: (error) => {
        reject(new Error(error.type === 'popup_closed' ? 'Google sign-in was canceled.' : 'Could not open Google sign-in.'))
      },
    })
    client.requestAccessToken({ prompt: chooseAccount ? 'select_account' : '' })
  })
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
  sha256Checksum: string
  appProperties?: { hanviZstdSha256?: string; hanviSqliteSha256?: string }
  size?: string
}

function checkedFile(value: DriveMetadata): DriveFile {
  if (!value?.id || !/^[0-9a-f]{64}$/i.test(value.sha256Checksum)) {
    throw new Error('Google Drive did not return the dictionary checksum. Check again.')
  }
  const sha256Checksum = value.sha256Checksum.toLowerCase()
  const { hanviZstdSha256, hanviSqliteSha256: sqliteSha256 } = value.appProperties ?? {}
  if (hanviZstdSha256 !== sha256Checksum || !sqliteSha256 || !/^[0-9a-f]{64}$/.test(sqliteSha256)) {
    throw new Error('The Drive dictionary is missing valid zstd checksums.')
  }
  const size = Number(value.size)
  return { id: value.id, sha256Checksum, sqliteSha256, size: Number.isSafeInteger(size) && size > 0 ? size : undefined }
}

export function sameDriveFile(a: DriveFile | null, b: DriveFile | null): boolean {
  return a?.id === b?.id && a?.sha256Checksum === b?.sha256Checksum && a?.sqliteSha256 === b?.sqliteSha256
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

  async find(): Promise<DriveFile | null> {
    const query = new URLSearchParams({
      spaces: 'appDataFolder',
      q: `name = '${fileName}' and trashed = false`,
      fields: `nextPageToken,files(${fields})`,
      pageSize: '2',
    })
    let found: DriveFile | null = null
    let pageToken: string | undefined
    do {
      const response = await this.request(`${api}?${query}`)
      const page = await response.json() as { files?: DriveMetadata[]; nextPageToken?: string }
      for (const file of page.files ?? []) {
        if (found) throw new Error('Multiple Hanvi dictionaries were found in Drive.')
        found = checkedFile(file)
      }
      pageToken = page.nextPageToken
      if (pageToken) query.set('pageToken', pageToken)
    } while (pageToken)
    return found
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
                expected: DriveFile | null, onProgress?: OnProgress): Promise<DriveFile> {
    const hash = await sha256(bytes)
    if (!sameDriveFile(await this.find(), expected)) throw new Error('The Drive copy changed. Check again.')
    const query = new URLSearchParams({ uploadType: 'resumable', fields })
    const start = await this.request(`${uploadApi}${expected ? '/' + encodeURIComponent(expected.id) : ''}?${query}`, {
      method: expected ? 'PATCH' : 'POST',
      headers: { 'Content-Type': 'application/json', 'X-Upload-Content-Type': 'application/octet-stream',
        'X-Upload-Content-Length': String(bytes.byteLength) },
      body: JSON.stringify({
        ...(expected ? {} : { name: fileName, parents: ['appDataFolder'] }),
        appProperties: { hanviZstdSha256: hash, hanviSqliteSha256: sqliteSha256 },
      }),
    })
    const session = start.headers.get('Location')
    const url = session && new URL(session)
    if (!url || url.protocol !== 'https:' || !url.hostname.endsWith('.googleapis.com')) {
      throw new Error('Google Drive did not provide an upload URL.')
    }
    const file = checkedFile(await this.upload(url, bytes, onProgress))
    if (file.sha256Checksum !== hash || file.sqliteSha256 !== sqliteSha256) {
      throw new Error('Could not verify the uploaded dictionary. Check Drive again.')
    }
    return file
  }
}
