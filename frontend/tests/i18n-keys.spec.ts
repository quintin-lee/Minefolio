import { describe, it, expect } from 'vitest'
import { zhCN } from '@/locales/zh-CN'
import { enUS } from '@/locales/en-US'

describe('i18n key completeness', () => {
  it('defines all previously missing i18n keys in both zhCN and enUS', () => {
    expect(zhCN.common.actions).toBeTruthy()
    expect(enUS.common.actions).toBeTruthy()
    expect(zhCN.common.refresh).toBeTruthy()
    expect(enUS.common.refresh).toBeTruthy()
    expect(zhCN.categories.selectCategory).toBeTruthy()
    expect(enUS.categories.selectCategory).toBeTruthy()
    expect(zhCN.settings.generateTokenFailed).toBeTruthy()
    expect(enUS.settings.generateTokenFailed).toBeTruthy()
    expect(zhCN.settings.passwordFailed).toBeTruthy()
    expect(enUS.settings.passwordFailed).toBeTruthy()
  })
})
