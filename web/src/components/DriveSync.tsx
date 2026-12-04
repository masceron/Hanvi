import { useLocale } from '../locale'
import { errorMessage, type Message } from '../i18n'
import * as Comlink from 'comlink'
import { useEffect, useEffectEvent, useRef, useState } from 'react'
import { core } from '../core/client'
import { authorizeDrive, defaultDriveClientId, DriveRequestError, GoogleDrive, loadDriveAuthorization,
  readDriveAccountHint, readDriveSession, sameDriveFile, saveDriveAccountHint, saveDriveSession,
  type DriveBaseline, type DriveFile } from '../core/drive'
import { download } from '../download'
import { ConfirmDialog } from './ConfirmDialog'
import { Modal } from './Modal'

const baselineKey = 'hanvi-drive-baseline'
const clientIdKey = 'hanvi-drive-web-client-id'
const transferLock = 'hanvi-drive-transfer'
type Operation = 'check' | 'publish' | 'download'
type Conflict = { operation: 'publish' | 'download'; file: DriveFile; local: string }

function TransferProgress({ percent, label }: { percent: number | null; label: string }) {
  return (
    <div className="drive-progress">
      <progress max={100} value={percent ?? undefined} aria-label={label} />
      {percent !== null && <span aria-hidden="true">{percent}%</span>}
    </div>
  )
}

function readBaseline(): DriveBaseline | null {
  try {
    return JSON.parse(localStorage.getItem(baselineKey) ?? 'null') as DriveBaseline | null
  } catch {
    return null
  }
}

function readClientId(): string {
  try {
    return localStorage.getItem(clientIdKey) ?? ''
  } catch {
    return ''
  }
}

interface DriveSyncProps {
  open: boolean
  canApply: boolean
  onClose: () => void
  onApplied: () => Promise<void>
  onUpdateAvailable: (message: Message) => void
}

export function DriveSync({ open, canApply, onClose, onApplied, onUpdateAvailable }: DriveSyncProps) {
  const { t } = useLocale()
  const [webClientId, setWebClientId] = useState(readClientId)
  const customClientId = webClientId.trim()
  const clientId = customClientId || defaultDriveClientId
  const [authorization, setAuthorization] = useState(() => readDriveSession(clientId))
  const [scriptReady, setScriptReady] = useState(false)
  const [busy, setBusy] = useState(false)
  const [status, setStatus] = useState<Message>(authorization
    ? 'Connected to Google Drive.' : 'Connect your Google account to sync the dictionary.')
  const [conflict, setConflict] = useState<Conflict | null>(null)
  const [exportMessage, setExportMessage] = useState<Message | null>(null)
  const [progress, setProgress] = useState<number | null>()
  const [exportProgress, setExportProgress] = useState<number | null>()
  const working = useRef(false)
  const allowed = useRef(canApply)
  const refreshReader = useRef(onApplied)
  const configured = clientId !== ''
  const canConnect = configured && scriptReady && !busy

  useEffect(() => { allowed.current = canApply }, [canApply])
  useEffect(() => { refreshReader.current = onApplied }, [onApplied])
  useEffect(() => {
    if (!open || !configured || scriptReady) return
    void loadDriveAuthorization().then(() => setScriptReady(true), (error: Error) => setStatus(errorMessage(error)))
  }, [open, configured, scriptReady])

  async function run(operation: Operation, confirm?: Conflict) {
    if (!authorization || working.current || !allowed.current) return
    working.current = true
    setBusy(true)
    try {
      const drive = new GoogleDrive(authorization.token)
      if (navigator.locks) {
        await navigator.locks.request(transferLock, { ifAvailable: true }, async (lock) => {
          if (lock) await reconcile(drive, operation, confirm)
          else if (operation !== 'check') setStatus('Another tab is syncing. Try again in a moment.')
        })
      } else {
        await reconcile(drive, operation, confirm)
      }
    } catch (error) {
      if (error instanceof DriveRequestError && error.status === 401) setAuthorization(null)
      setStatus(errorMessage(error))
    } finally {
      setProgress(undefined)
      working.current = false
      setBusy(false)
    }
  }

  async function reconcile(drive: GoogleDrive, operation: Operation, confirm?: Conflict) {
    if (!allowed.current) return
    const baseline = readBaseline()
    const remote = await drive.find()
    const baselineHash = baseline?.file?.sqliteSha256 ?? baseline?.file?.sha256Checksum
    const remoteChanged = remote?.id !== baseline?.file?.id || remote?.sqliteSha256 !== baselineHash
    if (operation !== 'publish' && !remote) {
      setStatus('Drive has no dictionary yet. Publish this dictionary to start.')
      return
    }
    if (operation === 'check' && !remoteChanged) {
      setStatus('The Drive dictionary is unchanged.')
      return
    }

    const local = await core.driveFingerprint()
    const localChanged = baseline?.file?.id !== remote?.id || local !== baseline?.local
    const remember = (file: DriveFile, fingerprint: string) =>
      localStorage.setItem(baselineKey, JSON.stringify({ file, local: fingerprint } satisfies DriveBaseline))

    if (confirm && (!sameDriveFile(remote, confirm.file) || confirm.local !== local)) {
      throw new Error('A dictionary changed since the prompt. Check again.')
    }
    if (remote?.sqliteSha256 === local) {
      remember(remote, local)
      setStatus('Both copies match.')
      return
    }
    if (!remoteChanged && !localChanged) {
      setStatus('Both copies are up to date.')
      return
    }
    const needsConfirmation = remote && (operation === 'publish' ? remoteChanged : localChanged)
    if (needsConfirmation && !confirm) {
      if (operation !== 'check') {
        setExportMessage(null)
        setConflict({ operation, file: remote, local })
      } else {
        const message = 'Drive has a different dictionary. Open Google Drive Sync to choose a copy.'
        setStatus(message)
        if (status !== message) onUpdateAvailable(message)
      }
      return
    }

    if (operation === 'publish') {
      setStatus('Preparing the dictionary for upload…')
      const snapshot = await core.driveSnapshot(local)
      const file = await drive.publish(snapshot, remote, (percent) => {
        setStatus('Uploading the dictionary to Drive…')
        setProgress(percent)
      })
      remember(file, local)
      setStatus('Published the local dictionary to Drive.')
    } else if (remote) {
      setStatus('Downloading the Drive dictionary…')
      const bytes = await drive.download(remote, setProgress)
      setProgress(undefined)
      if (!allowed.current) {
        setStatus('A Drive dictionary is available. Finish the current edit, then check again.')
        return
      }
      setStatus('Verifying the Drive dictionary…')
      const fingerprint = await core.applyDriveSnapshot(Comlink.transfer(bytes, [bytes.buffer]), local, remote.sqliteSha256)
      await refreshReader.current()
      remember(remote, fingerprint)
      setStatus('Loaded the Drive dictionary.')
    }
  }

  async function exportReplacedCopy(conflict: Conflict) {
    if (working.current) return
    const publishing = conflict.operation === 'publish'
    working.current = true
    setBusy(true)
    setExportMessage(publishing ? 'Downloading the Drive dictionary…' : 'Preparing the export…')
    try {
      if (publishing && !authorization) throw new Error('Reconnect Google Drive to export its dictionary.')
      if (publishing && authorization) {
        const bytes = await new GoogleDrive(authorization.token).download(conflict.file, setExportProgress)
        setExportProgress(undefined)
        setExportMessage('Preparing the export…')
        const sqlite = await core.decodeDriveSnapshot(Comlink.transfer(bytes, [bytes.buffer]), conflict.file.sqliteSha256)
        download('dict.drive.db', sqlite)
      } else {
        const bytes = await core.exportDriveLocalCopy(conflict.local)
        download('dict.local.db', bytes)
      }
      setExportMessage('Check your downloads before replacing the dictionary.')
    } catch (error) {
      if (error instanceof DriveRequestError && error.status === 401) setAuthorization(null)
      setExportMessage(errorMessage(error))
    } finally {
      setExportProgress(undefined)
      working.current = false
      setBusy(false)
    }
  }

  const check = useEffectEvent(() => {
    if (!conflict && document.visibilityState === 'visible') void run('check')
  })
  useEffect(() => {
    saveDriveSession(clientId, authorization)
    if (!authorization) return
    const expiry = window.setTimeout(() => {
      setAuthorization(null)
      setStatus('Google Drive access expired. Connect again.')
    }, Math.max(0, authorization.expiresAt - Date.now()))
    return () => window.clearTimeout(expiry)
  }, [authorization, clientId])

  useEffect(() => {
    if (!authorization || !canApply) return
    const initial = window.setTimeout(() => check(), 0)
    const timer = window.setInterval(() => check(), 60_000)
    const onFocus = () => check()
    window.addEventListener('focus', onFocus)
    return () => {
      window.clearTimeout(initial)
      window.clearInterval(timer)
      window.removeEventListener('focus', onFocus)
    }
  }, [authorization, canApply])

  useEffect(() => {
    if (!authorization || readDriveAccountHint(clientId)) return
    let current = true
    void new GoogleDrive(authorization.token).accountEmail().then((email) => {
      if (current && email) saveDriveAccountHint(clientId, email)
    }).catch(() => { /* Sync also works without an account hint. */ })
    return () => { current = false }
  }, [authorization, clientId])

  function connect(chooseAccount = false) {
    if (working.current || !canConnect) return
    try {
      if (customClientId) localStorage.setItem(clientIdKey, customClientId)
      else localStorage.removeItem(clientIdKey)
    } catch {
      setStatus('Could not save the Google Drive settings in this browser.')
      return
    }
    working.current = true
    setBusy(true)
    void authorizeDrive(clientId, chooseAccount)
      .then((access) => {
        saveDriveAccountHint(clientId, null)
        setConflict(null)
        setAuthorization(access)
        setStatus('Connected to Google Drive.')
      }, (error: Error) => setStatus(errorMessage(error)))
      .finally(() => {
        working.current = false
        setBusy(false)
      })
  }

  if (!open) return null
  return (
    <>
      <Modal
        title={t("Google Drive Sync")}
        className="confirm-dialog drive-sync-dialog"
        onClose={onClose}
        footer={(close) => (
          <>
            <div className="drive-account-actions">
              {authorization && (
                <button className="btn" disabled={busy} onClick={() => {
                  saveDriveAccountHint(clientId, null)
                  setAuthorization(null)
                  setStatus('Disconnected from Google Drive.')
                }}>{t("Disconnect")}</button>
              )}
              <button className="btn" disabled={!canConnect} onClick={() => connect(true)}>{t("Switch account")}</button>
            </div>
            <button className="btn close-popup-btn" onClick={close}>{t("Close")}</button>
          </>
        )}
      >
        <div className="popup-body confirm-body">
          <p role="status">{t(status)}</p>
          {progress !== undefined && <TransferProgress percent={progress} label={t("Drive transfer progress")} />}
          {!authorization && (
            <label>
              {t("Web client ID")}
              <input
                className="dict-input"
                value={webClientId}
                disabled={busy}
                autoComplete="off"
                spellCheck={false}
                placeholder={defaultDriveClientId ? t("Use this site’s default client ID") : undefined}
                onChange={(event) => setWebClientId(event.target.value)}
              />
            </label>
          )}
          <div className="drive-sync-actions">
            {authorization ? (
              <>
                <button className="btn" disabled={busy} onClick={() => void run('check')}>{t("Check now")}</button>
                <button className="btn btn-primary" disabled={busy} onClick={() => void run('publish')}>{t("Publish to Drive")}</button>
                <button className="btn" disabled={busy} onClick={() => void run('download')}>{t("Use Drive copy")}</button>
              </>
            ) : (
              <button className="btn btn-primary" disabled={!canConnect} onClick={() => connect()}>{t("Connect Google Drive")}</button>
            )}
          </div>
        </div>
      </Modal>
      {conflict && (
        <ConfirmDialog
          title={conflict.operation === 'publish' ? t("Replace the Drive dictionary?") : t("Replace the local dictionary?")}
          confirmLabel={conflict.operation === 'publish' ? t("Replace Drive copy") : t("Replace local copy")}
          extraAction={{
            label: conflict.operation === 'publish' ? t("Export Drive copy…") : t("Export local copy…"),
            onClick: () => void exportReplacedCopy(conflict),
          }}
          busy={busy}
          onConfirm={() => void run(conflict.operation, conflict)}
          onClose={() => setConflict(null)}
        >
          <p>{t(conflict.operation === 'publish'
            ? 'Would you like to export the Drive dictionary first?'
            : 'Would you like to export the local dictionary first?')}</p>
          {exportMessage && <p role="status">{t(exportMessage)}</p>}
          {exportProgress !== undefined && <TransferProgress percent={exportProgress} label={t("Drive export download progress")} />}
        </ConfirmDialog>
      )}
    </>
  )
}
