import { beforeEach, describe, expect, it } from 'vitest'
import { buildOAuthAuthUrl, consumeAndVerifyOAuthState } from '@/utils/oauth-state'

describe('OAuth callback state is single-use', () => {
  beforeEach(() => {
    sessionStorage.clear()
  })

  it('rejects a mismatched state', () => {
    const redirect = buildOAuthAuthUrl('https://github.com/login/oauth/authorize?client_id=abc')
    const state = new URL(redirect).searchParams.get('state') || ''
    expect(state.length).toBeGreaterThanOrEqual(16)
    expect(consumeAndVerifyOAuthState('wrong-state')).toBe(false)
  })

  it('accepts the matching state exactly once', () => {
    const redirect = buildOAuthAuthUrl('https://github.com/login/oauth/authorize?client_id=abc')
    const state = new URL(redirect).searchParams.get('state') || ''
    expect(consumeAndVerifyOAuthState(state)).toBe(true)
    expect(consumeAndVerifyOAuthState(state)).toBe(false)
  })
})
