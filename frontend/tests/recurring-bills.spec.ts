import { beforeEach, describe, expect, it, vi } from 'vitest'
import { recurringApi } from '@/api/recurring'
import { cashflowApi } from '@/api/cashflow'
import {
  isLiabilityAsset,
  requiresLiabilityAsset,
  supportsAmortization,
  useRecurringBills,
} from '@/composables/useRecurringBills'
import { zhCNRecurring } from '@/locales/zh-CN/recurring'
import { enUSRecurring } from '@/locales/en-US/recurring'

const mocks = vi.hoisted(() => ({
  get: vi.fn(),
  post: vi.fn(),
  put: vi.fn(),
  delete: vi.fn(),
}))

vi.mock('@/utils/http', () => ({
  default: {
    get: mocks.get,
    post: mocks.post,
    put: mocks.put,
    delete: mocks.delete,
  },
}))

function collectLeafKeys(obj: Record<string, unknown>, prefix = ''): string[] {
  const keys: string[] = []
  for (const [k, v] of Object.entries(obj)) {
    const path = prefix ? `${prefix}.${k}` : k
    if (v && typeof v === 'object' && !Array.isArray(v)) {
      keys.push(...collectLeafKeys(v as Record<string, unknown>, path))
    } else {
      keys.push(path)
    }
  }
  return keys.sort()
}

describe('recurringApi & cashflowApi bidirectional contract', () => {
  beforeEach(() => {
    vi.clearAllMocks()
  })

  it('calls recurring endpoints with expected paths, params, and Idempotency-Key', async () => {
    mocks.get.mockResolvedValue({ list: [], total: 0, page: 1, page_size: 20 })
    await recurringApi.listBills({ page: 1, page_size: 20, bill_type: 'loan', status: 'active' })
    expect(mocks.get).toHaveBeenCalledWith('/recurring-bills', {
      params: { page: 1, page_size: 20, bill_type: 'loan', status: 'active' },
    })

    await recurringApi.getBill(7)
    expect(mocks.get).toHaveBeenCalledWith('/recurring-bills/7')

    mocks.post.mockResolvedValue({
      id: 9,
      next_due_date: '2026-12-10',
      remaining_principal: '0.00',
    })
    await recurringApi.createBill(
      {
        name: 'Cloud',
        bill_type: 'subscription',
        funding_asset_id: 1,
        amount: '30.00',
        frequency: 'monthly',
        day_of_period: 10,
        start_date: '2026-12-10',
      },
      'idem-sub-9',
    )
    expect(mocks.post).toHaveBeenCalledWith(
      '/recurring-bills',
      expect.objectContaining({ name: 'Cloud' }),
      { headers: { 'Idempotency-Key': 'idem-sub-9' } },
    )

    await recurringApi.updateBill(9, { note: 'updated' })
    expect(mocks.put).toHaveBeenCalledWith('/recurring-bills/9', { note: 'updated' })

    await recurringApi.deleteBill(9)
    expect(mocks.delete).toHaveBeenCalledWith('/recurring-bills/9')

    await recurringApi.listOccurrences(9, { page: 1, page_size: 10 })
    expect(mocks.get).toHaveBeenCalledWith('/recurring-bills/9/occurrences', {
      params: { page: 1, page_size: 10 },
    })

    await recurringApi.listPending()
    expect(mocks.get).toHaveBeenCalledWith('/recurring-bills/pending')

    await recurringApi.confirmOccurrence(12, { actual_principal: '100.00' })
    expect(mocks.post).toHaveBeenCalledWith('/recurring-bills/occurrences/12/confirm', {
      actual_principal: '100.00',
    })

    await recurringApi.skipOccurrence(12)
    expect(mocks.post).toHaveBeenCalledWith('/recurring-bills/occurrences/12/skip')
  })

  it('passes include_outflows and horizon_days on cashflowApi.getCalendar', async () => {
    mocks.get.mockResolvedValue({
      year: 2026,
      month: 12,
      year_month: '2026-12',
      actual_total: 0,
      projected_total: 500,
      annual_projected_total: 6000,
      events: [],
      outflows: [],
      outflow_projected_total: '120.00',
      net_projected_total: '380.00',
      shortfall_warnings: [],
    })
    await cashflowApi.getCalendar(2026, 12, { include_outflows: true, horizon_days: 90 })
    expect(mocks.get).toHaveBeenCalledWith('/cashflow/calendar', {
      params: { year: 2026, month: 12, include_outflows: true, horizon_days: 90 },
    })
  })
})

describe('useRecurringBills composable & helpers', () => {
  beforeEach(() => {
    vi.clearAllMocks()
  })

  it('classifies liability assets and bill types accurately', () => {
    expect(isLiabilityAsset({ asset_type: 'loan' })).toBe(true)
    expect(isLiabilityAsset({ asset_type: 'credit_card' })).toBe(true)
    expect(isLiabilityAsset({ asset_type: 'other_liability' })).toBe(true)
    expect(isLiabilityAsset({ asset_type: 'cash' })).toBe(false)

    expect(requiresLiabilityAsset('loan')).toBe(true)
    expect(requiresLiabilityAsset('installment')).toBe(true)
    expect(requiresLiabilityAsset('credit_card_bill')).toBe(true)
    expect(requiresLiabilityAsset('subscription')).toBe(false)

    expect(supportsAmortization('loan')).toBe(true)
    expect(supportsAmortization('installment')).toBe(true)
    expect(supportsAmortization('credit_card_bill')).toBe(false)
  })

  it('loads bills/pending, enforces credit card auto_post=false, and executes confirm/skip/toggle', async () => {
    mocks.get.mockImplementation((url: string) => {
      if (url === '/recurring-bills') {
        return Promise.resolve({
          list: [
            {
              id: 1,
              user_id: 1,
              ledger_id: 1,
              name: 'Mortgage',
              bill_type: 'loan',
              funding_asset_id: 10,
              funding_asset_name: 'Bank',
              liability_asset_id: 20,
              liability_asset_name: 'Loan',
              category_id: null,
              category_name: '',
              tag_ids: [],
              currency: 'CNY',
              amount: '1000000.00',
              remaining_principal: '950000.00',
              amortization_method: 'equal_installment',
              annual_rate_pct: '3.60',
              total_periods: 360,
              completed_periods: 10,
              frequency: 'monthly',
              day_of_period: 15,
              statement_day: 0,
              start_date: '2026-01-15',
              end_date: '',
              next_due_date: '2026-12-15',
              lead_days: 3,
              auto_post: false,
              status: 'active',
              note: '',
              created_at: '',
              updated_at: '',
            },
          ],
          total: 1,
        })
      }
      if (url === '/recurring-bills/pending') {
        return Promise.resolve({
          items: [
            {
              id: 55,
              bill_id: 1,
              period_no: 11,
              period_date: '2026-12-15',
              principal_amount: '2000.00',
              interest_amount: '2850.00',
              fee_amount: '0.00',
              total_amount: '4850.00',
              status: 'pending',
              expense_id: null,
              transfer_id: null,
              last_error: '',
            },
          ],
          shortfall_warnings: [
            {
              asset_id: 10,
              asset_name: 'Bank',
              currency: 'CNY',
              bill_count: 1,
              masked: false,
              available_balance: '1000.00',
              due_total: '4850.00',
              shortfall: '3850.00',
            },
          ],
        })
      }
      return Promise.resolve({})
    })

    const state = useRecurringBills()
    await state.loadAll()
    expect(state.bills.value).toHaveLength(1)
    expect(state.total.value).toBe(1)
    expect(state.pendingItems.value).toHaveLength(1)
    expect(state.shortfallWarnings.value).toHaveLength(1)

    mocks.post.mockResolvedValue({
      id: 2,
      next_due_date: '2026-12-20',
      remaining_principal: '0.00',
    })
    await state.createBill({
      name: 'CMB Credit',
      bill_type: 'credit_card_bill',
      funding_asset_id: 10,
      liability_asset_id: 21,
      amount: '0.00',
      frequency: 'monthly',
      day_of_period: 20,
      start_date: '2026-12-20',
      auto_post: true,
    })
    expect(mocks.post).toHaveBeenCalledWith(
      '/recurring-bills',
      expect.objectContaining({ bill_type: 'credit_card_bill', auto_post: false }),
      { headers: undefined },
    )

    mocks.put.mockResolvedValue(undefined)
    const nextStatus = await state.toggleStatus(state.bills.value[0])
    expect(nextStatus).toBe('paused')

    mocks.post.mockResolvedValue({ occurrence_id: 55, status: 'confirmed' })
    await state.confirmOccurrence(55, { actual_principal: '2000.00' })
    expect(mocks.post).toHaveBeenCalledWith('/recurring-bills/occurrences/55/confirm', {
      actual_principal: '2000.00',
    })

    mocks.post.mockResolvedValue({ occurrence_id: 55, status: 'skipped' })
    await state.skipOccurrence(55)
    expect(mocks.post).toHaveBeenCalledWith('/recurring-bills/occurrences/55/skip')

    mocks.post.mockResolvedValue({
      summary: {
        principal_total: '120000.00',
        interest_total: '2347.20',
        fee_total: '0.00',
        repayment_total: '122347.20',
        first_period_amount: '10195.60',
        last_period_amount: '10195.60',
      },
      schedule: [],
    })
    const preview = await state.previewAmortization({
      principal: '120000.00',
      currency: 'CNY',
      amortization_method: 'equal_installment',
      annual_rate_pct: '3.60',
      total_periods: 12,
      start_date: '2026-12-10',
    })
    expect(preview.summary.principal_total).toBe('120000.00')
    expect(state.previewResult.value?.summary.repayment_total).toBe('122347.20')
  })

  it('maintains 100% key parity between zh-CN and en-US recurring locales', () => {
    const zhKeys = collectLeafKeys(zhCNRecurring)
    const enKeys = collectLeafKeys(enUSRecurring)
    expect(zhKeys).toEqual(enKeys)
    expect(zhKeys.length).toBeGreaterThan(40)
  })
})
