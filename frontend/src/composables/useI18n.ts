import { createI18n } from 'vue-i18n'
import { zhCN } from '@/locales/zh-CN'
import { enUS } from '@/locales/en-US'

export type AppLocale = 'zh-CN' | 'en-US'
export const LOCALE_STORAGE_KEY = 'minefolio_locale'

function readStoredLocale(): AppLocale {
  try {
    return localStorage.getItem(LOCALE_STORAGE_KEY) === 'en-US' ? 'en-US' : 'zh-CN'
  } catch {
    return 'zh-CN'
  }
}

const i18n = createI18n({
  legacy: false,
  locale: readStoredLocale(),
  fallbackLocale: 'en-US',
  messages: {
    'zh-CN': zhCN,
    'en-US': enUS,
  },
})

export function setLocale(next: AppLocale): void {
  i18n.global.locale.value = next
  try {
    localStorage.setItem(LOCALE_STORAGE_KEY, next)
  } catch {
    // ignore storage errors in restricted contexts
  }
}

export const useI18n = () => {
  const { t, locale } = i18n.global

  return {
    t,
    locale,
    setLocale,
  }
}

export const useAppLocale = useI18n

export default i18n
