import { useLocale } from '../locale'
import { errorMessage, message, type Message } from '../i18n'
import * as Comlink from 'comlink'
import { useEffect, useEffectEvent, useId, useImperativeHandle, useRef, useState, type Ref } from 'react'
import { writeClipboard } from '../clipboard'
import { core } from '../core/client'
import { authorizeDrive, defaultDriveClientId, DriveRequestError, GoogleDrive, loadDriveAuthorization,
  readDriveAccountHint, readDriveSession, restoreDriveAuthorization, sameDriveFile, saveDriveAccountHint, saveDriveSession,
  type DriveBaseline, type DriveFile } from '../core/drive'
import { deleteCloudNovel, listCloudNovels, publishNovels, readCloudNovel, readCloudNovelText, type CloudNovel,
  type NovelReadingState } from '../core/driveNovels'
import { timeDriveStep, type DriveTiming } from '../core/driveTiming'
import { download, sanitizeFileNamePart } from '../download'
import { ConfirmDialog } from './ConfirmDialog'
import { Modal } from './Modal'

const baselineKey = 'hanvi-drive-baseline'
const clientIdKey = 'hanvi-drive-web-client-id'
const transferLock = 'hanvi-drive-transfer'
const syncInterval = 60_000
type Operation = 'check' | 'automatic' | 'exit' | 'publish' | 'download'
type DriveView = 'home' | 'dictionary' | 'versions' | 'novels'
type Conflict = { file: DriveFile; local: string; selected?: DriveFile }
type TransferReports = Partial<Record<'Upload' | 'Download', string>>

function formatTimingReport(direction: 'Upload' | 'Download', timings: DriveTiming[], total: number,
  sqliteBytes: number, wireBytes: number) {
  const mb = (bytes: number) => `${(bytes / 1e6).toFixed(2)} MB`
  const ms = (duration: number) => `${Math.round(duration)} ms`
  const steps = timings.flatMap(({ step, ms: duration, details }) => [
    `${step}: ${ms(duration)}`,
    ...(details?.map((detail) => `  ${detail.step}: ${ms(detail.ms)}`) ?? []),
  ])
  return [`${direction} (${mb(sqliteBytes)} SQLite, ${mb(wireBytes)} on Drive)`, ...steps, `Total: ${ms(total)}`].join('\n')
}

function TransferProgress({ percent, label }: { percent: number | null; label: string }) {
  return (
    <div className="drive-progress">
      <progress max={100} value={percent ?? undefined} aria-label={label} />
      {percent !== null && <span aria-hidden="true">{percent}%</span>}
    </div>
  )
}

interface DriveCardListProps {
  label: string
  rows: { id: string; title: string; details: string }[]
  selectedId: string
  disabled: boolean
  onSelect: (id: string) => void
}

function DriveCardList({ label, rows, selectedId, disabled, onSelect }: DriveCardListProps) {
  const group = useId()
  return (
    <fieldset className="drive-card-list" aria-label={label} disabled={disabled}>
      {rows.map(({ id, title, details }) => (
        <label className="drive-card" key={id}>
          <input type="radio" name={group} checked={id === selectedId} onChange={() => onSelect(id)} />
          <span className="drive-card-copy">
            <span className="drive-card-title">{title}</span>
            {details && <span className="drive-card-details">{details}</span>}
          </span>
        </label>
      ))}
    </fieldset>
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

export interface DriveSyncHandle {
  restoreConnection: () => void
}

interface DriveSyncProps {
  ref?: Ref<DriveSyncHandle>
  open: boolean
  openNovels: boolean
  canApply: boolean
  recentNovelsForDrive: () => AsyncIterable<NovelReadingState & { text: string }>
  onOpenNovel: (fingerprint: string, text: string, state: NovelReadingState) => Promise<void>
  onClose: () => void
  onApplied: () => Promise<void>
  onUpdateAvailable: (message: Message) => void
}

export function DriveSync({ ref, open, openNovels, canApply, recentNovelsForDrive, onOpenNovel,
  onClose, onApplied, onUpdateAvailable }: DriveSyncProps) {
  const { language, t } = useLocale()
  const [webClientId, setWebClientId] = useState(readClientId)
  const customClientId = webClientId.trim()
  const clientId = customClientId || defaultDriveClientId
  const [authorization, setAuthorization] = useState(() => readDriveSession(clientId))
  const [scriptReady, setScriptReady] = useState(false)
  const [busy, setBusy] = useState(false)
  const [restoring, setRestoring] = useState(false)
  const [status, setStatus] = useState<Message | null>(authorization
    ? 'Connected to Google Drive.' : 'Connect your Google account to sync dictionaries and novels.')
  const [conflict, setConflict] = useState<Conflict | null>(null)
  const [view, setView] = useState<DriveView>('home')
  const [versions, setVersions] = useState<DriveFile[]>([])
  const [versionId, setVersionId] = useState('')
  const [versionToDelete, setVersionToDelete] = useState<DriveFile | null>(null)
  const selectedVersion = versions.find((file) => file.id === versionId) ?? versions[0]
  const [cloudNovels, setCloudNovels] = useState<CloudNovel[]>([])
  const [novelFingerprint, setNovelFingerprint] = useState('')
  const [novelToDelete, setNovelToDelete] = useState<CloudNovel | null>(null)
  const selectedNovel = cloudNovels.find((copy) => copy.fingerprint === novelFingerprint) ?? cloudNovels[0]
  const showingNovels = openNovels || view === 'novels'
  const browsingNovels = showingNovels && Boolean(authorization)
  const showingHome = !openNovels && Boolean(authorization) && view === 'home'
  const showingDictionary = !openNovels && Boolean(authorization) && view === 'dictionary'
  const showingVersions = !openNovels && Boolean(authorization) && view === 'versions'
  const [exportMessage, setExportMessage] = useState<Message | null>(null)
  const [progress, setProgress] = useState<number | null>()
  const [timingReports, setTimingReports] = useState<TransferReports>({})
  const [timingCopyMessage, setTimingCopyMessage] = useState<Message | null>(null)
  const timingText = [timingReports.Upload, timingReports.Download].filter(Boolean).join('\n\n')
  const working = useRef(false)
  const accountLookup = useRef<AbortController | null>(null)
  const declined = useRef<DriveFile | null>(null)
  const allowed = useRef(canApply)
  const refreshReader = useRef(onApplied)
  const configured = clientId !== ''
  const canConnect = configured && scriptReady && !busy

  useEffect(() => { allowed.current = canApply }, [canApply])
  useEffect(() => { refreshReader.current = onApplied }, [onApplied])
  useEffect(() => {
    if (!configured || scriptReady || (!open && !readDriveAccountHint(clientId))) return
    let current = true
    void loadDriveAuthorization().then(() => {
      if (current) setScriptReady(true)
    }, (error: Error) => {
      if (current && open) setStatus(errorMessage(error))
    })
    return () => { current = false }
  }, [open, configured, scriptReady, clientId])

  function reportError(error: unknown) {
    if (error instanceof DriveRequestError && error.status === 401) setAuthorization(null)
    setStatus(errorMessage(error))
  }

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
      reportError(error)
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

  function resumeNovel(copy: CloudNovel) {
    return transfer(async (drive) => {
      setStatus('Downloading novel…')
      const { text, reading } = await readCloudNovel(drive, copy)
      await onOpenNovel(copy.fingerprint, text, reading)
      setStatus(null)
      setView('home')
    })
  }

  function downloadNovelSource(copy: CloudNovel) {
    return transfer(async (drive) => {
      setStatus('Downloading novel…')
      const text = await readCloudNovelText(drive, copy)
      const title = sanitizeFileNamePart(copy.state.description ?? '').replace(/\.txt$/i, '')
      download(`${title || copy.fingerprint.slice(0, 8)}.txt`, text)
      setStatus('Check your downloads for the novel text.')
    }, { needsLocalDictionary: false })
  }

  function syncRecentNovels() {
    return transfer(async (drive) => {
      setStatus('Syncing recent novels…')
      const count = await publishNovels(drive, recentNovelsForDrive())
      await refreshNovels(drive)
      setStatus(count ? message('Synced {0} recent novel(s).', count) : 'No recent novel files are available to sync.')
    })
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

  function downloadVersion(file: DriveFile) {
    return transfer(async (drive) => {
      setStatus('Downloading the Drive dictionary…')
      await exportDriveCopy(drive, file, setProgress)
      setStatus('Check your downloads for the exported dictionary.')
    }, { needsLocalDictionary: false })
  }

  function refreshVersions() {
    return transfer(async (drive) => {
      setStatus('Loading Drive versions…')
      const files = await drive.find()
      setVersions(files)
      setStatus(files.length ? null : 'Drive has no dictionary yet. Publish this dictionary to start.')
    }, { needsLocalDictionary: false })
  }

  function navigate(next: DriveView) {
    if (showingNovels || view === 'versions' || next === 'novels') setStatus(null)
    setView(next)
  }

  async function reconcile(drive: GoogleDrive, operation: Operation, selected?: DriveFile, confirm?: Conflict) {
    if (!allowed.current) return
    const started = performance.now()
    const timings: DriveTiming[] = []
    const report = (direction: 'Upload' | 'Download', sqliteBytes: number, wireBytes: number) => {
      const text = formatTimingReport(direction, timings, performance.now() - started, sqliteBytes, wireBytes)
      setTimingReports((reports) => ({ ...reports, [direction]: text }))
      setTimingCopyMessage(null)
    }
    const baseline = readBaseline()
    const files = await timeDriveStep(timings, 'List Drive versions', () => drive.find())
    const newest = files[0] ?? null
    const remote = selected ? files.find((file) => sameDriveFile(file, selected)) ?? null : newest
    if (selected && !remote) throw new Error('The Drive copy changed. Check again.')
    const olderVersion = !!selected && remote?.id !== newest?.id
    const remoteHash = remote && (remote.sqliteSha256 || remote.sha256Checksum)
    const baselineLineage = baseline?.file?.lineage ?? baseline?.file?.id
    const sameLineage = remote !== null && remote.lineage === baselineLineage
    const baselineHash = baseline?.file?.sqliteSha256 || baseline?.file?.sha256Checksum
    const atBaseline = sameLineage && remote?.id === baseline?.file?.id && remoteHash === baselineHash
    const automatic = operation === 'automatic' || operation === 'exit'
    const firstPublish = automatic && !remote && !baseline?.file
    if (operation !== 'publish' && !remote && !firstPublish) {
      setStatus('Drive has no dictionary yet. Publish this dictionary to start.')
      return
    }
    if ((operation === 'check' && atBaseline) || (automatic && remote && baseline?.file?.createdTime &&
      Date.parse(remote.createdTime) < Date.parse(baseline.file.createdTime))) {
      setStatus('The Drive dictionary is unchanged.')
      return
    }
    if (operation !== 'publish' && remote && !remoteHash) {
      setStatus('Google Drive did not return the dictionary checksum. Check again.')
      return
    }

    const local = await timeDriveStep(timings, 'Read local dictionary fingerprint (worker)', () => core.driveFingerprint())
    const remember = (file: DriveFile, fingerprint: string, olderVersion = false) =>
      localStorage.setItem(baselineKey, JSON.stringify({ file, local: fingerprint, olderVersion } satisfies DriveBaseline))

    if (confirm && (!sameDriveFile(remote, confirm.file) || confirm.local !== local)) {
      throw new Error('A dictionary changed since the prompt. Check again.')
    }
    if (atBaseline && automatic && (local === baseline?.local || baseline?.olderVersion)) {
      setStatus('The Drive dictionary is unchanged.')
      return
    }
    if (operation !== 'publish' && remote && remoteHash === local) {
      remember(remote, local, olderVersion)
      setStatus('Both copies match.')
      return
    }
    const publishing = operation === 'publish' || firstPublish || (automatic && atBaseline)
    if (remote && !publishing && !confirm) {
      if (operation !== 'exit' && document.visibilityState === 'visible' && allowed.current &&
        (!automatic || !sameDriveFile(declined.current, remote))) {
        setExportMessage(null)
        setConflict({ file: remote, local, selected })
      }
      const message = 'Drive has a different dictionary. Open Google Drive Sync to choose a copy.'
      setStatus(message)
      if (status !== message) onUpdateAvailable(message)
      return
    }

    if (publishing) {
      if (!allowed.current) return
      setStatus('Preparing the dictionary for upload…')
      const prepareStarted = performance.now()
      const snapshot = await core.driveSnapshot(local)
      timings.push({ step: 'Prepare upload (worker total)', ms: performance.now() - prepareStarted, details: snapshot.timings })
      const parent = files.find((file) => file.id === baseline?.file?.id)
      const { file, cleanupPending } = await timeDriveStep(timings, 'Publish on Drive', () =>
        drive.publish(snapshot, remote, parent?.id, (percent) => {
          setStatus('Uploading the dictionary to Drive…')
          setProgress(percent)
        }))
      remember(file, local)
      report('Upload', snapshot.sqliteBytes, snapshot.bytes.byteLength)
      setStatus(cleanupPending ? 'Published to Drive. Old versions could not all be deleted.' : 'Published the local dictionary to Drive.')
    } else if (remote) {
      setStatus('Downloading the Drive dictionary…')
      const bytes = await timeDriveStep(timings, 'Download and verify compressed file', () => drive.download(remote, setProgress))
      const wireBytes = bytes.byteLength
      setProgress(undefined)
      const latest = await timeDriveStep(timings, 'Recheck Drive versions', () => drive.find())
      const available = selected ? latest.some((file) => sameDriveFile(file, remote)) : sameDriveFile(latest[0] ?? null, remote)
      if (!available) throw new Error('The Drive copy changed. Check again.')
      if (!allowed.current) {
        setStatus('A Drive dictionary is available. Finish the current edit, then check again.')
        return
      }
      setStatus('Verifying the Drive dictionary…')
      const applyStarted = performance.now()
      const applied = await core.applyDriveSnapshot(Comlink.transfer(bytes, [bytes.buffer]), local, remote.sqliteSha256)
      timings.push({ step: 'Apply download (worker total)', ms: performance.now() - applyStarted, details: applied.timings })
      await timeDriveStep(timings, 'Refresh reader', refreshReader.current)
      const restoringOlderVersion = !!selected && remote.id !== latest[0]?.id
      if (restoringOlderVersion) declined.current = latest[0] ?? null
      remember(remote, applied.fingerprint, restoringOlderVersion)
      report('Download', applied.sqliteBytes, wireBytes)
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

  const syncAutomatically = useEffectEvent((leaving: boolean) => {
    if (!leaving && open && (view === 'versions' || showingNovels)) return
    void transfer(async (drive) => {
      if (!conflict) {
        try {
          await reconcile(drive, leaving ? 'exit' : 'automatic')
        } catch (error) {
          reportError(error)
          if (error instanceof DriveRequestError && error.status === 401) return
        }
      }
      await publishNovels(drive, recentNovelsForDrive(), true)
    }, { quiet: true })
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
    const syncVisible = () => { if (document.visibilityState === 'visible') syncAutomatically(false) }
    const syncOnVisibilityChange = () => syncAutomatically(document.visibilityState !== 'visible')
    const syncOnPageHide = () => syncAutomatically(true)
    const initial = window.setTimeout(syncVisible, 0)
    const timer = window.setInterval(syncVisible, syncInterval)
    document.addEventListener('visibilitychange', syncOnVisibilityChange)
    window.addEventListener('pagehide', syncOnPageHide)
    return () => {
      window.clearTimeout(initial)
      window.clearInterval(timer)
      document.removeEventListener('visibilitychange', syncOnVisibilityChange)
      window.removeEventListener('pagehide', syncOnPageHide)
    }
  }, [authorization, canApply])

  useEffect(() => {
    if (!authorization || readDriveAccountHint(clientId)) return
    const lookup = new AbortController()
    accountLookup.current = lookup
    void new GoogleDrive(authorization.token).accountEmail().then((email) => {
      if (!lookup.signal.aborted && email) saveDriveAccountHint(clientId, email)
    }).catch(() => { /* Sync also works without an account hint. */ })
    return () => lookup.abort()
  }, [authorization, clientId])

  useImperativeHandle(ref, () => ({
    restoreConnection() {
      if (authorization && authorization.expiresAt > Date.now()) return
      const account = readDriveAccountHint(clientId)
      if (account && clientId === (readClientId() || defaultDriveClientId)) connect(false, account)
    },
  }))

  function connect(chooseAccount = false, rememberedAccount?: string) {
    if (working.current || !canConnect) return
    if (rememberedAccount) {
      setAuthorization(null)
      setRestoring(true)
      setStatus('Reconnecting to Google Drive…')
    } else {
      try {
        if (customClientId) localStorage.setItem(clientIdKey, customClientId)
        else localStorage.removeItem(clientIdKey)
      } catch {
        setStatus('Could not save the Google Drive settings in this browser.')
        return
      }
    }
    working.current = true
    setBusy(true)
    const request = rememberedAccount ? restoreDriveAuthorization(clientId, rememberedAccount)
      : authorizeDrive(clientId, chooseAccount ? 'select_account' : '')
    void request
      .then((access) => {
        if (!rememberedAccount) saveDriveAccountHint(clientId, null)
        declined.current = null
        setConflict(null)
        setView('home')
        setVersions([])
        setCloudNovels([])
        setAuthorization(access)
        setStatus('Connected to Google Drive.')
      }, (error: Error) => setStatus(rememberedAccount
        ? 'Could not reconnect to Google Drive automatically. Connect again.' : errorMessage(error)))
      .finally(() => {
        working.current = false
        setRestoring(false)
        setBusy(false)
      })
  }

  function formatDate(value?: string, timeStyle: 'short' | 'medium' = 'short') {
    const date = new Date(value ?? '')
    return Number.isNaN(date.getTime()) ? t("Unknown date")
      : date.toLocaleString(language, { dateStyle: 'short', timeStyle })
  }

  const sizeFormat = showingVersions ? new Intl.NumberFormat(language, {
    style: 'unit', unit: 'megabyte', maximumFractionDigits: 1,
  }) : null
  const title = showingNovels ? t("Drive novels") : showingVersions ? t("Drive versions")
    : showingDictionary ? t("Drive dictionary") : t("Google Drive Sync")

  return (
    <>
      {open && <Modal
        title={title}
        className={`confirm-dialog drive-sync-dialog${browsingNovels || showingVersions ? ' drive-list-dialog' : ''}`}
        onClose={() => {
          navigate('home')
          setNovelToDelete(null)
          onClose()
        }}
        footer={(close) => {
          const closeButton = <button className="btn close-popup-btn" onClick={close}>{t("Close")}</button>
          if (browsingNovels) return (
            <>
              <button className="btn btn-danger-outline drive-list-delete" disabled={busy || !selectedNovel}
                onClick={() => setNovelToDelete(selectedNovel ?? null)}>{t("Delete from Drive")}</button>
              {closeButton}
              <button className="btn" disabled={busy || !selectedNovel}
                onClick={() => { if (selectedNovel) void downloadNovelSource(selectedNovel) }}>{t("Download source")}</button>
              <button className="btn btn-primary" disabled={busy || !canApply || !selectedNovel}
                onClick={() => { if (selectedNovel) void resumeNovel(selectedNovel) }}>{t("Resume reading")}</button>
            </>
          )
          if (showingVersions) return (
            <>
              <button className="btn btn-danger-outline drive-list-delete" disabled={busy || !selectedVersion}
                onClick={() => setVersionToDelete(selectedVersion ?? null)}>{t("Delete")}</button>
              {closeButton}
              <button className="btn" disabled={busy || !selectedVersion?.sha256Checksum}
                onClick={() => { if (selectedVersion) void downloadVersion(selectedVersion) }}>{t("Download…")}</button>
              <button className="btn btn-primary" disabled={busy || !canApply || !selectedVersion?.sha256Checksum}
                onClick={() => { if (selectedVersion) void run('download', selectedVersion) }}>{t("Use version")}</button>
            </>
          )
          if (showingDictionary) return closeButton
          return <>
            <div className="drive-account-actions">
              {(authorization || readDriveAccountHint(clientId)) && (
                <button className="btn" disabled={busy} onClick={() => {
                  accountLookup.current?.abort()
                  saveDriveAccountHint(clientId, null)
                  saveDriveSession(clientId, null)
                  setAuthorization(null)
                  setConflict(null)
                  setView('home')
                  setVersions([])
                  setCloudNovels([])
                  setStatus('Disconnected from Google Drive.')
                }}>{t("Disconnect")}</button>
              )}
              <button className="btn" disabled={!canConnect} onClick={() => connect(true)}>{t("Switch account")}</button>
            </div>
            {closeButton}
          </>
        }}
      >
        <div className="popup-body confirm-body">
          {status && !showingHome && <p role="status">{t(status)}</p>}
          {progress !== undefined && <TransferProgress percent={progress} label={t("Drive transfer progress")} />}
          {showingHome && (
            <div className="drive-home-choices">
              <button className="btn" disabled={busy} onClick={() => navigate('dictionary')}>{t("Dictionary")}</button>
              <button className="btn" disabled={busy} onClick={() => navigate('novels')}>{t("Novels")}</button>
            </div>
          )}
          {showingDictionary && (
            <>
              <div className="drive-list-toolbar">
                <button className="btn drive-list-back" disabled={busy} title={t("Back to Drive Sync")}
                  onClick={() => navigate('home')}>{t("Back")}</button>
                <button className="btn" disabled={busy || !canApply} onClick={() => void run('check')}>{t("Check now")}</button>
              </div>
              <div className="drive-sync-actions">
                <button className="btn btn-primary" disabled={busy || !canApply} title={t("Publishing keeps the five newest versions on Drive.")}
                  onClick={() => void run('publish')}>{t("Publish to Drive")}</button>
                <button className="btn" disabled={busy || !canApply} title={t("Use the newest dictionary on Drive.")}
                  onClick={() => void run('download')}>{t("Use newest copy")}</button>
              </div>
              <button className="btn" disabled={busy} onClick={() => {
                navigate('versions')
                setVersions([])
                void refreshVersions()
              }}>{t("Version history")}</button>
              {timingText && (
                <details className="drive-timings">
                  <summary>{t("Dictionary sync timings")}</summary>
                  <pre>{timingText}</pre>
                  <button className="btn" onClick={async () => {
                    setTimingCopyMessage(await writeClipboard(timingText)
                      ? 'Sync timings copied.' : 'Could not copy the sync timings.')
                  }}>{t("Copy timings")}</button>
                  {timingCopyMessage && <p role="status">{t(timingCopyMessage)}</p>}
                </details>
              )}
            </>
          )}
          {browsingNovels && (
            <>
              <div className="drive-list-toolbar">
                {!openNovels && <button className="btn drive-list-back" disabled={busy} title={t("Back to Drive Sync")}
                  onClick={() => navigate('home')}>{t("Back")}</button>}
                <button className="btn" disabled={busy} onClick={() => void transfer(refreshNovels,
                  { needsLocalDictionary: false })}>{t("Refresh")}</button>
                <button className="btn" disabled={busy || !canApply}
                  title={t("Sync sends the available recent novels and their reading state to Google Drive.")}
                  onClick={() => void syncRecentNovels()}>{t("Sync recent novels")}</button>
              </div>
              {selectedNovel && <DriveCardList label={t("Drive novels")} disabled={busy}
                selectedId={selectedNovel.fingerprint} onSelect={setNovelFingerprint}
                rows={cloudNovels.map((copy) => ({
                  id: copy.fingerprint,
                  title: copy.state.description || copy.fingerprint.slice(0, 8),
                  details: `${formatDate(copy.state.modifiedTime)} · ${copy.state.appProperties?.hanviDevice?.trim() ||
                    t(message("Device {0}", copy.device.slice(0, 8)))}`,
                }))} />}
            </>
          )}
          {showingVersions && (
            <>
              <div className="drive-list-toolbar">
                <button className="btn drive-list-back" disabled={busy}
                  title={t("Back to Drive dictionary")} onClick={() => navigate('dictionary')}>{t("Back")}</button>
                <button className="btn" disabled={busy} onClick={() => void refreshVersions()}>{t("Refresh")}</button>
              </div>
              {selectedVersion && <DriveCardList label={t("Drive versions")} disabled={busy}
                selectedId={selectedVersion.id} onSelect={setVersionId}
                rows={versions.map((file, index) => ({
                  id: file.id,
                  title: formatDate(file.createdTime, 'medium'),
                  details: [index === 0 && t("Newest"), file.size && sizeFormat?.format(file.size / 1e6)]
                    .filter(Boolean).join(' · '),
                }))} />}
            </>
          )}
          {!authorization && !restoring && (
            <>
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
              <button className="btn btn-primary" disabled={!canConnect} onClick={() => connect()}>{t("Connect Google Drive")}</button>
            </>
          )}
        </div>
      </Modal>}
      {open && showingNovels && novelToDelete && (
        <ConfirmDialog title={t("Delete novel from Drive?")} confirmLabel={t("Delete from Drive")} busy={busy}
          onClose={() => setNovelToDelete(null)} onConfirm={() => void transfer(async (drive) => {
            await deleteCloudNovel(drive, novelToDelete.fingerprint)
            await refreshNovels(drive)
          }, { needsLocalDictionary: false })}>
          <p>{t("This deletes this text version and all its saved reading states from Drive. Local copies stay on this device.")}</p>
        </ConfirmDialog>
      )}
      {open && showingVersions && versionToDelete && (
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
      {canApply && conflict && (
        <ConfirmDialog
          title={t("Replace the local dictionary?")}
          confirmLabel={t("Replace local copy")}
          extraAction={{
            label: t("Export local copy…"),
            onClick: () => void exportReplacedCopy(conflict),
          }}
          busy={busy}
          onConfirm={() => void run('download', conflict.selected, conflict)}
          onClose={() => {
            declined.current = conflict.file
            setConflict(null)
          }}
        >
          <p>{t("This will overwrite the local dictionary with the selected Drive copy.")}</p>
          <p>{t("Would you like to export your local dictionary first?")}</p>
          {exportMessage && <p role="status">{t(exportMessage)}</p>}
        </ConfirmDialog>
      )}
    </>
  )
}
