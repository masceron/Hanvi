import { createContext, useContext } from 'react'
import { translator, type Language, type Translate } from './i18n'

export const LocaleContext = createContext<{ language: Language; t: Translate }>({
  language: 'en',
  t: translator('en'),
})

export function useLocale() {
  return useContext(LocaleContext)
}
