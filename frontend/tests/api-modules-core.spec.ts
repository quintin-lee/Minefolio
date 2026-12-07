import { describe, it, expect, vi, beforeEach } from 'vitest'

const { getMock, postMock, putMock, deleteMock } = vi.hoisted(() => ({
  getMock: vi.fn(),
  postMock: vi.fn(),
  putMock: vi.fn(),
  deleteMock: vi.fn(),
}))

vi.mock('@/utils/http', () => ({
  default: {
    get: (...args: unknown[]) => getMock(...args),
    post: (...args: unknown[]) => postMock(...args),
    put: (...args: unknown[]) => putMock(...args),
    delete: (...args: unknown[]) => deleteMock(...args),
  },
}))

vi.mock('@/api/tasks', () => ({
  resolveMaybeAsync: async (v: unknown) => v,
}))

import { authApi } from '@/api/auth'
import { ledgerApi } from '@/api/ledgers'
import { accountsApi } from '@/api/accounts'
import { transactionsApi } from '@/api/transactions'
import { dailyExpensesApi } from '@/api/daily_expenses'
import { importRulesApi } from '@/api/importRules'
import { adminUsersApi } from '@/api/admin_users'

beforeEach(() => {
  vi.clearAllMocks()
  getMock.mockResolvedValue({})
  postMock.mockResolvedValue({})
  putMock.mockResolvedValue({})
  deleteMock.mockResolvedValue({})
})

describe('authApi', () => {
  it('invokes all auth and 2FA/OAuth endpoints', async () => {
    await authApi.login('u', 'enc')
    await authApi.logout('tok')
    await authApi.logout()
    await authApi.register('u', 'enc')
    await authApi.me()
    await authApi.changePassword('old', 'new')
    await authApi.get2FaStatus()
    await authApi.setup2Fa()
    await authApi.enable2Fa('123456')
    await authApi.disable2Fa({ code: '123456' })
    await authApi.disable2Fa()
    await authApi.verify2FaLogin('tmp', '123456')
    await authApi.getOAuthProviders()
    await authApi.oauthCallback({ provider: 'github', code: 'abc' })

    expect(postMock).toHaveBeenCalledWith('/auth/login', { username: 'u', password_enc: 'enc' })
    expect(postMock).toHaveBeenCalledWith('/auth/logout', undefined, {
      headers: { Authorization: 'Bearer tok' },
    })
    expect(postMock).toHaveBeenCalledWith('/auth/logout', undefined, undefined)
    expect(getMock).toHaveBeenCalledWith('/auth/me')
    expect(putMock).toHaveBeenCalledWith('/auth/password', {
      old_password_enc: 'old',
      new_password_enc: 'new',
    })
    expect(getMock).toHaveBeenCalledWith('/auth/2fa/status')
    expect(postMock).toHaveBeenCalledWith('/auth/2fa/verify-login', {
      temp_token: 'tmp',
      code: '123456',
    })
    expect(getMock).toHaveBeenCalledWith('/auth/oauth/providers')
  })
})

describe('ledgerApi', () => {
  it('invokes all ledger and member endpoints', async () => {
    await ledgerApi.list({ page: 1, page_size: 20 })
    await ledgerApi.create({ name: 'Family' })
    await ledgerApi.get(2)
    await ledgerApi.update(2, { name: 'Home' })
    await ledgerApi.delete(2)
    await ledgerApi.listMembers(2)
    await ledgerApi.addMember(2, 'bob')
    await ledgerApi.updateMember(2, 9, 'viewer')
    await ledgerApi.removeMember(2, 9)
    await ledgerApi.createInviteCode(2)
    await ledgerApi.joinByInvite('INV123')

    expect(getMock).toHaveBeenCalledWith('/ledgers', { params: { page: 1, page_size: 20 } })
    expect(postMock).toHaveBeenCalledWith('/ledgers', { name: 'Family' })
    expect(getMock).toHaveBeenCalledWith('/ledgers/2')
    expect(putMock).toHaveBeenCalledWith('/ledgers/2', { name: 'Home' })
    expect(deleteMock).toHaveBeenCalledWith('/ledgers/2')
    expect(postMock).toHaveBeenCalledWith('/ledgers/2/members', { username: 'bob', role: 'editor' })
    expect(putMock).toHaveBeenCalledWith('/ledgers/2/members/9', { role: 'viewer' })
    expect(deleteMock).toHaveBeenCalledWith('/ledgers/2/members/9')
    expect(postMock).toHaveBeenCalledWith('/ledgers/2/invite-code')
    expect(postMock).toHaveBeenCalledWith('/ledgers/join', { invite_code: 'INV123' })
  })
})

describe('accountsApi', () => {
  it('invokes CRUD, permissions, and reconcile endpoints', async () => {
    await accountsApi.list({ page: 1, page_size: 50 })
    await accountsApi.get(3)
    await accountsApi.create({ name: 'Card', institution: 'bank_card' } as any)
    await accountsApi.update(3, { name: 'NewCard' } as any)
    await accountsApi.delete(3)
    await accountsApi.listPermissions(1, 3)
    await accountsApi.batchSetPermissions(1, 3, [])
    await accountsApi.listMemberPermissions(1, 7)
    await accountsApi.batchSetMemberPermissions(1, 7, [])
    await accountsApi.deletePermission(1, 3, 7)
    await accountsApi.previewReconcile(3)
    await accountsApi.commitReconcile(3, { items: [] } as any)

    expect(getMock).toHaveBeenCalledWith('/accounts/3')
    expect(postMock).toHaveBeenCalledWith('/accounts/3/reconcile/preview', {})
    expect(postMock).toHaveBeenCalledWith('/accounts/3/reconcile/commit', { items: [] })
  })
})

describe('transactionsApi & dailyExpensesApi', () => {
  it('invokes transaction endpoints including monthly & CSV', async () => {
    await transactionsApi.list({ page: 1 })
    await transactionsApi.monthly('2026-12')
    await transactionsApi.create({ asset_id: 1, amount: 100 } as any)
    await transactionsApi.update(4, { asset_id: 1, amount: 200 } as any)
    await transactionsApi.delete(4)
    await transactionsApi.exportCsv()
    await transactionsApi.importCsv('a,b\n1,2')

    expect(getMock).toHaveBeenCalledWith('/transactions/monthly', { params: { month: '2026-12' } })
    expect(getMock).toHaveBeenCalledWith('/export/transactions', { responseType: 'blob' })
    expect(postMock).toHaveBeenCalledWith(
      '/import/transactions',
      'a,b\n1,2',
      expect.objectContaining({ headers: { 'Content-Type': 'text/csv; charset=utf-8' } }),
    )
  })

  it('invokes daily expense endpoints including monthly & CSV', async () => {
    await dailyExpensesApi.list({ page: 2 })
    await dailyExpensesApi.create({ amount: 50 } as any)
    await dailyExpensesApi.update(5, { amount: 60 } as any)
    await dailyExpensesApi.delete(5)
    await dailyExpensesApi.monthly(2026, 12)
    await dailyExpensesApi.exportCsv()
    await dailyExpensesApi.importCsv('date,amount\n2026-12-01,10')

    expect(getMock).toHaveBeenCalledWith('/daily-expenses/monthly', {
      params: { year: 2026, month: 12 },
    })
    expect(getMock).toHaveBeenCalledWith('/export/daily-expenses', { responseType: 'blob' })
  })
})

describe('importRulesApi & adminUsersApi', () => {
  it('invokes import rule CRUD and reset', async () => {
    await importRulesApi.list({ page: 1 })
    await importRulesApi.get(1)
    await importRulesApi.create({ keyword: 'coffee' })
    await importRulesApi.update(1, { keyword: 'tea' })
    await importRulesApi.delete(1)
    await importRulesApi.resetDefaults()

    expect(getMock).toHaveBeenCalledWith('/import-rules/1')
    expect(postMock).toHaveBeenCalledWith('/import-rules/reset-defaults')
  })

  it('invokes admin user management endpoints', async () => {
    await adminUsersApi.list({ role: 'admin' })
    await adminUsersApi.create({ username: 'alice', password_enc: 'enc', role: 'user' })
    await adminUsersApi.update(2, { disabled: true })
    await adminUsersApi.resetPassword(2, 'new_enc')
    await adminUsersApi.disable2Fa(2)
    await adminUsersApi.remove(2)

    expect(getMock).toHaveBeenCalledWith('/admin/users', { params: { role: 'admin' } })
    expect(postMock).toHaveBeenCalledWith('/admin/users/2/reset-password', {
      new_password_enc: 'new_enc',
    })
    expect(postMock).toHaveBeenCalledWith('/admin/users/2/disable-2fa')
    expect(deleteMock).toHaveBeenCalledWith('/admin/users/2')
  })
})
