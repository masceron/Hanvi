import { vietnamese } from './vietnamese'

export type Language = 'en' | 'vi'
export type MessageKey = keyof typeof vietnamese
export type Message = MessageKey | { key: MessageKey; values: MessageValue[] } | { raw: string }
type MessageValue = Message | string | number | null | undefined

export function message(key: MessageKey, ...values: MessageValue[]): Message {
  return { key, values }
}

export function errorMessage(error: unknown): Message {
  const detail = error instanceof Error ? error.message : String(error)
  const text = detail.startsWith('Error: ') ? detail.slice(7) : detail
  if (Object.hasOwn(vietnamese, text)) return text as MessageKey
  // Comlink sends worker errors as text. Keep variable diagnostic details with their messages.
  const http = /^Google Drive request failed \(HTTP (\d+)\)\.$/.exec(text)
  if (http) return message('Google Drive request failed (HTTP {0}).', http[1])
  const fetch = /^Failed to fetch (.+): (\d+)$/.exec(text)
  if (fetch) return message('Failed to fetch {0}: {1}', fetch[1], fetch[2])
  const imported = /^Imported for this tab only: the browser could not store it \(([\s\S]*)\)\.$/.exec(text)
  if (imported) return message('Imported for this tab only: the browser could not store it ({0}).', imported[1])
  return { raw: detail }
}

export function translator(language: Language) {
  function format(source: Message, ...values: MessageValue[]): string {
    if (typeof source !== 'string') {
      if ('raw' in source) return source.raw
      return format(source.key, ...source.values)
    }

    const template = language === 'vi' ? vietnamese[source] : source
    return template.replace(/\{(\d+)\}/g, (_, index: string) => {
      const value = values[Number(index)]
      return value && typeof value === 'object' ? format(value) : String(value ?? '')
    })
  }
  return format
}

export type Translate = ReturnType<typeof translator>
