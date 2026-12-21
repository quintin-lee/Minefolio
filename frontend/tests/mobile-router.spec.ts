import { describe, it, expect } from 'vitest'
import mobileRouter from '@/router/mobile'

describe('mobile router route registration', () => {
  it('registers /oauth/callback on the mobile router as a public route', () => {
    const oauthRoute = mobileRouter.getRoutes().find((r) => r.path === '/oauth/callback')
    expect(oauthRoute).toBeTruthy()
    expect(oauthRoute?.meta.requiresAuth).toBe(false)
  })
})
