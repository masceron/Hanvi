import { useLocale } from '../locale'
import { errorMessage, message, type Message } from '../i18n'
import * as Comlink from 'comlink'
import { useEffect, useEffectEvent, useRef, useState } from 'react'
import { core } from '../core/client'
import { authorizeDrive, defaultDriveClientId, DriveRequestError, GoogleDrive, loadDriveAuthorization,
  readDriveAccountHint, readDriveSession, sameDriveFile, saveDriveAccountHint, saveDriveSession,
  type DriveBaseline, type DriveFile } from '../core/drive'
import { deleteCloudNovel, listCloudNovels, publishNovels, readCloudNovel, type CloudNovel,
  type NovelReadingState } from '../core/driveNovels'
import { download } from '../download'
import { ConfirmDialog } from './ConfirmDialog'
import { Modal } from './Modal'

const baselineKey = 'hanvi-drive-baseline'
const clientIdKey = 'hanvi-drive-web-client-id'
const transferLock = 'hanvi-drive-transfer'
type Operation = 'check' | 'publish' | 'download'
type Conflict = { file: DriveFile; local: string; selected?: DriveFile }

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
  openNovels: boolean
  canApply: boolean
  recentNovelsForDrive: () => AsyncIterable<NovelReadingState & { text: string }>
  onOpenNovel: (fingerprint: string, text: string, state: NovelReadingState) => Promise<void>
  onClose: () => void
  onApplied: () => Promise<void>
  onUpdateAvailable: (message: Message) => void
}

export function DriveSync({ open, openNovels, canApply, recentNovelsForDrive, onOpenNovel,
  onClose, onApplied, onUpdateAvailable }: DriveSyncProps) {
  const { language, t } = useLocale()
  const [webClientId, setWebClientId] = useState(readClientId)
  const customClientId = webClientId.trim()
  const clientId = customClientId || defaultDriveClientId
  const [authorization, setAuthorization] = useState(() => readDriveSession(clientId))
  const [scriptReady, setScriptReady] = useState(false)
  const [busy, setBusy] = useState(false)
  const [status, setStatus] = useState<Message | null>(authorization
    ? 'Connected to Google Drive.' : 'Connect your Google account to sync the dictionary.')
  const [conflict, setConflict] = useState<Conflict | null>(null)
  const [versionsOpen, setVersionsOpen] = useState(false)
  const [versions, setVersions] = useState<DriveFile[]>([])
  const [versionId, setVersionId] = useState('')
  const [versionToDelete, setVersionToDelete] = useState<DriveFile | null>(null)
  const selectedVersion = versions.find((file) => file.id === versionId) ?? versions[0]
  const showingVersions = Boolean(authorization) && versionsOpen
  const [novelsOpen, setNovelsOpen] = useState(false)
  const [cloudNovels, setCloudNovels] = useState<CloudNovel[]>([])
  const [novelId, setNovelId] = useState('')
  const [novelToDelete, setNovelToDelete] = useState<CloudNovel | null>(null)
  const selectedNovel = cloudNovels.find((copy) => copy.state.id === novelId) ?? cloudNovels[0]
  const showingNovels = openNovels || novelsOpen
  const [exportMessage, setExportMessage] = useState<Message | null>(null)
  const [progress, setProgress] = useState<number | null>()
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

  async function transfer(task: (drive: GoogleDrive) => Promise<void>, { quiet = false, needsLocalDictionary = true } = {}) {
    if (!authorization || working.current || (needsLocalDictionary && !allowed.current)) return
    working.current = true
    setBusy(true)
    try {
      const drive = new GoogleDrive(authorization.token)
      if (navigator.locks) {
        await navigator.locks.request(transferLock, { ifAvailable: true }, async (lock) => {
          if (lock) await task(drive)
          else if (!quiet) setStatus('Another tab is syncing. Try again in a moment.')
        })
      } else {
        await task(drive)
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

  async function refreshNovels(drive: GoogleDrive) {
    const novels = listCloudNovels(await drive.novelFiles())
    setCloudNovels(novels)
    setStatus(novels.length ? null : 'No novels on Drive.')
  }

  const loadNovels = useEffectEvent(() => void transfer(refreshNovels, { needsLocalDictionary: false }))
  useEffect(() => {
    if (!open || !showingNovels || !authorization) return
    const timer = window.setTimeout(() => loadNovels(), 0)
    return () => window.clearTimeout(timer)
  }, [open, showingNovels, authorization])

  function run(operation: Operation, selected?: DriveFile, confirm?: Conflict) {
    return transfer((drive) => reconcile(drive, operation, selected, confirm), { quiet: operation === 'check' })
  }

  async function exportDriveCopy(drive: GoogleDrive, file: DriveFile, reportProgress: (percent: number | null) => void) {
    const bytes = await drive.download(file, reportProgress)
    const sqlite = await core.decodeDriveSnapshot(Comlink.transfer(bytes, [bytes.buffer]), file.sqliteSha256)
    download('dict.drive.db', sqlite)
  }

  function refreshVersions() {
    return transfer(async (drive) => {
      setStatus('Loading Drive versions…')
      const files = await drive.find()
      setVersions(files)
      setStatus(files.length ? null : 'Drive has no dictionary yet. Publish this dictionary to start.')
    }, { needsLocalDictionary: false })
  }

  function closeVersions() {
    setVersionsOpen(false)
    setStatus('Connected to Google Drive.')
  }

  async function reconcile(drive: GoogleDrive, operation: Operation, selected?: DriveFile, confirm?: Conflict) {
    if (!allowed.current) return
    const baseline = readBaseline()
    const files = await drive.find()
    const newest = files[0] ?? null
    const remote = selected ? files.find((file) => sameDriveFile(file, selected)) ?? null : newest
    if (selected && !remote) throw new Error('The Drive copy changed. Check again.')
    const olderVersion = !!selected && remote?.id !== newest?.id
    const remoteHash = remote && (remote.sqliteSha256 || remote.sha256Checksum)
    const baselineLineage = baseline?.file?.lineage ?? baseline?.file?.id
    const sameLineage = remote !== null && remote.lineage === baselineLineage
    const baselineHash = baseline?.file?.sqliteSha256 || baseline?.file?.sha256Checksum
    const remoteChanged = !sameLineage || remoteHash !== baselineHash
    if (operation !== 'publish' && !remote) {
      setStatus('Drive has no dictionary yet. Publish this dictionary to start.')
      return
    }
    if (operation === 'check' && !remoteChanged) {
      setStatus('The Drive dictionary is unchanged.')
      return
    }
    if (operation !== 'publish' && !remoteHash) {
      setStatus('Google Drive did not return the dictionary checksum. Check again.')
      return
    }

    const local = await core.driveFingerprint()
    const localChanged = !sameLineage || local !== baseline?.local
    const remember = (file: DriveFile, fingerprint: string, olderVersion = false) =>
      localStorage.setItem(baselineKey, JSON.stringify({ file, local: fingerprint, olderVersion } satisfies DriveBaseline))

    if (confirm && (!sameDriveFile(remote, confirm.file) || confirm.local !== local)) {
      throw new Error('A dictionary changed since the prompt. Check again.')
    }
    if (operation !== 'publish' && remote && remoteHash === local) {
      remember(remote, local, olderVersion)
      setStatus('Both copies match.')
      return
    }
    const followsBaseline = !baseline?.olderVersion &&
      (remote?.id === baseline?.file?.id || remote?.parentId === baseline?.file?.id)
    const needsConfirmation = remote && operation !== 'publish' && (olderVersion || localChanged ||
      (operation === 'check' && !followsBaseline))
    if (needsConfirmation && !confirm) {
      if (operation !== 'check') {
        setExportMessage(null)
        setConflict({ file: remote, local, selected })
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
      const parent = files.find((file) => file.id === baseline?.file?.id)
      const { file, cleanupPending } = await drive.publish(snapshot, remote, parent?.id, (percent) => {
        setStatus('Uploading the dictionary to Drive…')
        setProgress(percent)
      })
      remember(file, local)
      setStatus(cleanupPending ? 'Published to Drive. Old versions could not all be deleted.' : 'Published the local dictionary to Drive.')
    } else if (remote) {
      setStatus('Downloading the Drive dictionary…')
      const bytes = await drive.download(remote, setProgress)
      setProgress(undefined)
      const latest = await drive.find()
      const available = selected ? latest.some((file) => sameDriveFile(file, remote)) : sameDriveFile(latest[0] ?? null, remote)
      if (!available) throw new Error('The Drive copy changed. Check again.')
      if (!allowed.current) {
        setStatus('A Drive dictionary is available. Finish the current edit, then check again.')
        return
      }
      setStatus('Verifying the Drive dictionary…')
      const fingerprint = await core.applyDriveSnapshot(Comlink.transfer(bytes, [bytes.buffer]), local, remote.sqliteSha256)
      await refreshReader.current()
      remember(remote, fingerprint, !!selected && remote.id !== latest[0]?.id)
      setStatus('Loaded the Drive dictionary.')
    }
  }

  async function exportReplacedCopy(conflict: Conflict) {
    if (working.current) return
    working.current = true
    setBusy(true)
    setExportMessage('Preparing the export…')
    try {
      const bytes = await core.exportDriveLocalCopy(conflict.local)
      download('dict.local.db', bytes)
      setExportMessage('Check your downloads before replacing the dictionary.')
    } catch (error) {
      setExportMessage(errorMessage(error))
    } finally {
      working.current = false
      setBusy(false)
    }
  }

  const check = useEffectEvent(() => {
    if (!conflict && !(open && (versionsOpen || showingNovels)) && document.visibilityState === 'visible') void run('check')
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
        setVersionsOpen(false)
        setVersions([])
        setCloudNovels([])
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
        title={showingNovels ? t("Drive novels") : showingVersions ? t("Drive versions") : t("Google Drive Sync")}
        className="confirm-dialog drive-sync-dialog"
        onClose={() => {
          if (showingVersions) closeVersions()
          setNovelsOpen(false)
          setNovelToDelete(null)
          onClose()
        }}
        footer={(close) => (
          <>
            <div className="drive-account-actions">
              {authorization && (
                <button className="btn" disabled={busy} onClick={() => {
                  saveDriveAccountHint(clientId, null)
                  setAuthorization(null)
                  setVersionsOpen(false)
                  setVersions([])
                  setCloudNovels([])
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
          {status && <p role="status">{t(status)}</p>}
          {progress !== undefined && <TransferProgress percent={progress} label={t("Drive transfer progress")} />}
          {showingNovels && authorization && (
            <>
              <p>{t("Sync sends the available recent novels and their reading state to Google Drive.")}</p>
              {selectedNovel && (
                <>
                  <select className="dict-input" aria-label={t("Drive novels")} size={Math.min(8, Math.max(2, cloudNovels.length))}
                    disabled={busy} value={selectedNovel.state.id} onChange={(event) => setNovelId(event.target.value)}>
                    {cloudNovels.map((copy) => (
                      <option key={copy.state.id} value={copy.state.id}>
                        {copy.state.description || copy.fingerprint.slice(0, 8)} · {new Date(copy.state.modifiedTime).toLocaleString(language)} · {copy.device.slice(0, 8)}
                      </option>
                    ))}
                  </select>
                  <div className="drive-sync-actions">
                    <button className="btn" disabled={busy || !canApply} onClick={() => void transfer(async (drive) => {
                      setStatus('Downloading novel…')
                      const { text, reading } = await readCloudNovel(drive, selectedNovel)
                      await onOpenNovel(selectedNovel.fingerprint, text, reading)
                      setNovelsOpen(false)
                    })}>{t("Resume selected copy")}</button>
                    <button className="btn btn-danger-outline" disabled={busy}
                      onClick={() => setNovelToDelete(selectedNovel)}>{t("Delete from Drive")}</button>
                  </div>
                </>
              )}
              <div className="drive-sync-actions">
                <button className="btn btn-primary" disabled={busy || !canApply} onClick={() => void transfer(async (drive) => {
                  setStatus('Syncing recent novels…')
                  const count = await publishNovels(drive, recentNovelsForDrive())
                  await refreshNovels(drive)
                  setStatus(count ? message('Synced {0} recent novel(s).', count) : 'No recent novel files are available to sync.')
                })}>{t("Sync recent novels")}</button>
                <button className="btn" disabled={busy} onClick={() => void transfer(refreshNovels,
                  { needsLocalDictionary: false })}>{t("Refresh")}</button>
                {!openNovels && <button className="btn" disabled={busy}
                  onClick={() => { setNovelsOpen(false); setStatus('Connected to Google Drive.') }}>{t("Back to Drive Sync")}</button>}
              </div>
            </>
          )}
          {!showingNovels && showingVersions && (
            <>
              {selectedVersion && (
                <>
                  <select className="dict-input" aria-label={t("Drive versions")} size={Math.min(6, Math.max(2, versions.length))}
                    disabled={busy} value={selectedVersion.id} onChange={(event) => setVersionId(event.target.value)}>
                    {versions.map((file, index) => (
                      <option key={file.id} value={file.id}>
                        {file.createdTime ? new Date(file.createdTime).toLocaleString(language) : t("Unknown date")}
                        {file.size ? ` · ${new Intl.NumberFormat(language, { style: 'unit', unit: 'megabyte',
                          maximumFractionDigits: 1 }).format(file.size / 1e6)}` : ''}
                        {index === 0 ? ` · ${t("Newest")}` : ''}
                      </option>
                    ))}
                  </select>
                  <div className="drive-sync-actions">
                    <button className="btn btn-primary" disabled={busy || !canApply || !selectedVersion.sha256Checksum}
                      onClick={() => void run('download', selectedVersion)}>{t("Use selected version")}</button>
                    <button className="btn" disabled={busy || !selectedVersion.sha256Checksum} onClick={() => void transfer(async (drive) => {
                      setStatus('Downloading the Drive dictionary…')
                      await exportDriveCopy(drive, selectedVersion, setProgress)
                      setStatus('Check your downloads for the exported dictionary.')
                    }, { needsLocalDictionary: false })}>{t("Download…")}</button>
                    <button className="btn btn-danger-outline" disabled={busy}
                      onClick={() => setVersionToDelete(selectedVersion)}>{t("Delete")}</button>
                  </div>
                </>
              )}
              <div className="drive-sync-actions">
                <button className="btn" disabled={busy} onClick={closeVersions}>{t("Back to Drive Sync")}</button>
                <button className="btn" disabled={busy} onClick={() => void refreshVersions()}>{t("Refresh")}</button>
              </div>
            </>
          )}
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
          {(!authorization || (!showingNovels && !showingVersions)) && (
            <div className="drive-sync-actions">
              {authorization ? (
                <>
                  <button className="btn" disabled={busy} onClick={() => void run('check')}>{t("Check now")}</button>
                  <button className="btn btn-primary" disabled={busy} title={t("Publishing keeps the five newest versions on Drive.")}
                    onClick={() => void run('publish')}>{t("Publish to Drive")}</button>
                  <button className="btn" disabled={busy} title={t("Use the newest dictionary on Drive.")}
                    onClick={() => void run('download')}>{t("Use Drive copy")}</button>
                  <button className="btn" disabled={busy} onClick={() => {
                    setVersionsOpen(true)
                    setVersions([])
                    void refreshVersions()
                  }}>{t("Drive versions")}</button>
                  <button className="btn" disabled={busy} onClick={() => setNovelsOpen(true)}>{t("Drive novels")}</button>
                </>
              ) : (
                <button className="btn btn-primary" disabled={!canConnect} onClick={() => connect()}>{t("Connect Google Drive")}</button>
              )}
            </div>
          )}
        </div>
      </Modal>
      {showingNovels && novelToDelete && (
        <ConfirmDialog title={t("Delete novel from Drive?")} confirmLabel={t("Delete from Drive")} busy={busy}
          onClose={() => setNovelToDelete(null)} onConfirm={() => void transfer(async (drive) => {
            await deleteCloudNovel(drive, novelToDelete.fingerprint)
            await refreshNovels(drive)
          }, { needsLocalDictionary: false })}>
          <p>{t("This deletes this text version and all its saved reading states from Drive. Local copies stay on this device.")}</p>
        </ConfirmDialog>
      )}
      {showingVersions && versionToDelete && (
        <ConfirmDialog title={t("Delete Drive version?")} confirmLabel={t("Delete")} busy={busy}
          onClose={() => setVersionToDelete(null)} onConfirm={() => {
            void transfer(async (drive) => {
              await drive.deleteVersion(versionToDelete)
              setVersions((files) => files.filter((file) => file.id !== versionToDelete.id))
              setStatus('Drive version deleted.')
            }, { needsLocalDictionary: false })
          }}>
          <p>{t("This permanently deletes the selected version from Google Drive.")}</p>
        </ConfirmDialog>
      )}
      {conflict && (
        <ConfirmDialog
          title={t("Replace the local dictionary?")}
          confirmLabel={t("Replace local copy")}
          extraAction={{
            label: t("Export local copy…"),
            onClick: () => void exportReplacedCopy(conflict),
          }}
          busy={busy}
          onConfirm={() => void run('download', conflict.selected, conflict)}
          onClose={() => setConflict(null)}
        >
          <p>{t("Would you like to export your local dictionary first?")}</p>
          {exportMessage && <p role="status">{t(exportMessage)}</p>}
        </ConfirmDialog>
      )}
    </>
  )
}
