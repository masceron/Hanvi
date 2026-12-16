import { checkAppendTarget } from './openNovelSource'

export function sanitizeFileNamePart(name: string): string {
  let cleaned = ''
  for (const ch of name) {
    const code = ch.charCodeAt(0)
    if (code < 0x20 || code === 0x7f || '<>:"/\\|?*'.includes(ch)) {
      cleaned += ' '
    } else {
      cleaned += ch
    }
  }
  return cleaned.replace(/\s+/g, ' ').trim().replace(/[. ]+$/, '')
}

// Offers text, or a binary file, to the user as a downloaded file.
export function download(fileName: string, data: string | Uint8Array<ArrayBuffer>) {
  const type = typeof data === 'string' ? 'text/plain;charset=utf-8' : 'application/octet-stream'
  const url = URL.createObjectURL(new Blob([data], { type }))
  const a = document.createElement('a')
  a.href = url
  a.download = fileName
  a.click()
  // Some browsers (Safari) start reading a large blob only after click() returns.
  setTimeout(() => URL.revokeObjectURL(url), 60_000)
}

export async function appendText(handle: FileSystemFileHandle, text: string) {
  const file = await handle.getFile()
  let last = '\n'
  try {
    await file.stream().pipeThrough(new TextDecoderStream('utf-8', { fatal: true }))
      .pipeTo(new WritableStream<string>({ write: (chunk) => { last = chunk.at(-1) ?? last } }))
  } catch {
    throw new Error('Choose a UTF-8 text file.')
  }
  const needsBreak = last !== '\n' && last !== '\r' && !text.startsWith('\n') && !text.startsWith('\r')
  const options = { keepExistingData: true, mode: 'exclusive' as const }
  await checkAppendTarget(handle)
  const stream = await handle.createWritable(options)
  try {
    await stream.write({ type: 'write', position: file.size, data: needsBreak && text ? '\n' + text : text })
    const latest = await handle.getFile()
    if (latest.size !== file.size || latest.lastModified !== file.lastModified) {
      throw new Error('The file changed while saving. Try again.')
    }
    await stream.close()
  } catch (error) {
    await stream.abort().catch(() => {})
    throw error
  }
}
