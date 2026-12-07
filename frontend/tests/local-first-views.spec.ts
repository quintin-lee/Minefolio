import { describe, it, expect, beforeEach, vi } from 'vitest'
import { initLocalDb, resetLocalDb, flushPersist, run } from '@/db/local'
import { aggregateMonthlyReport } from '@/composables/mobile/useLocalMonthlyReport'
import { deriveLocalHoldings } from '@/composables/mobile/useLocalHoldings'
import { saveViewCache } from '@/composables/mobile/useViewCache'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

async function reloadDb() {
  vi.resetModules()
  const fresh = await import('@/db/local')
  await fresh.initLocalDb()
  return fresh
}

beforeEach(async () => {
  localStorage.clear()
  localStorage.setItem('minefolio_active_ledger_id', '1')
  resetLocalDb()
  await initLocalDb()
})

function seedCategories() {
  run('INSERT INTO categories (id, name, type, asset_type, currency) VALUES (?,?,?,?,?)', [
    10,
    '餐饮',
    'expense',
    'cash',
    'CNY',
  ])
  run('INSERT INTO categories (id, name, type, asset_type, currency) VALUES (?,?,?,?,?)', [
    11,
    '工资',
    'income',
    'cash',
    'CNY',
  ])
  run('INSERT INTO categories (id, name, type, asset_type, currency) VALUES (?,?,?,?,?)', [
    12,
    '股票',
    'asset',
    'stock',
    'CNY',
  ])
  run('INSERT INTO categories (id, name, type, asset_type, currency) VALUES (?,?,?,?,?)', [
    13,
    '现金',
    'asset',
    'cash',
    'CNY',
  ])
}

describe('local-first views', () => {
  it('aggregates monthly report with categories, tags, soft-delete and ledger filters', () => {
    seedCategories()
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [1, 10, 1, 'expense', 30, 'CNY', '2026-11-01', 1],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [2, 10, 1, 'expense', 20, 'CNY', '2026-11-02', 1],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [3, 11, 1, 'income', 100, 'CNY', '2026-11-03', 1],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [4, 10, 1, 'expense', 999, 'CNY', '2026-11-04', 2],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, __deleted) VALUES (?,?,?,?,?,?,?,?)',
      [5, 10, 1, 'expense', 888, 'CNY', '2026-11-05', 1],
    )
    run('INSERT INTO tags (id, name, color) VALUES (?,?,?)', [20, '午餐', '#fff'])
    run('INSERT INTO expense_tags (expense_id, tag_id, __deleted) VALUES (?,?,0)', [1, 20])
    run('INSERT INTO expense_tags (expense_id, tag_id, __deleted) VALUES (?,?,1)', [2, 20])

    const report = aggregateMonthlyReport(2026, 11)
    expect(report.total_income).toBe(100)
    expect(report.total_expense).toBe(50)
    expect(report.balance).toBe(50)
    expect(report.by_category).toEqual([
      expect.objectContaining({ name: '餐饮', amount: 50, pct: 100 }),
    ])
    expect(report.by_tag).toEqual([
      expect.objectContaining({ tag_name: '午餐', amount: 30, count: 1 }),
    ])
    expect(report.daily_breakdown).toEqual([
      { date: '2026-11-01', income: 0, expense: 30 },
      { date: '2026-11-02', income: 0, expense: 20 },
      { date: '2026-11-03', income: 100, expense: 0 },
    ])
  })

  it('groups same-day timed expense_date rows into a single daily breakdown bucket', () => {
    seedCategories()
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [1, 10, 1, 'expense', 18, 'CNY', '2026-11-30 08:15:00', 1],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [2, 10, 1, 'expense', 32, 'CNY', '2026-11-30 21:45:10', 1],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [3, 11, 1, 'income', 50, 'CNY', '2026-11-30', 1],
    )

    const report = aggregateMonthlyReport(2026, 11)
    expect(report.daily_breakdown).toEqual([{ date: '2026-11-30', income: 50, expense: 50 }])
  })

  it('derives only investment holdings with approximate current value', () => {
    seedCategories()
    run(
      'INSERT INTO assets (id, category_id, name, currency, quantity, net_value, cost_basis, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [1, 12, '股票', 'CNY', 10, 12, 100, 1],
    )
    run(
      'INSERT INTO assets (id, category_id, name, currency, quantity, net_value, cost_basis, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [2, 13, '现金', 'CNY', 100, 1, 100, 1],
    )

    const { report, approximate } = deriveLocalHoldings()
    expect(approximate).toBe(true)
    expect(report.holdings.length).toBe(1)
    expect(report.holdings[0]).toEqual(
      expect.objectContaining({
        asset_id: 1,
        current_value: 120,
        floating_pnl: 20,
        floating_pct: 20,
        realized_pnl: 0,
      }),
    )
    expect(report.summary.total_market_value).toBe(120)
    expect(report.summary.total_realized_pnl).toBe(0)
  })

  it('derives gold holdings by quote source and symbol while excluding cash/liability', () => {
    seedCategories()
    run('INSERT INTO categories (id, name, type, asset_type, currency) VALUES (?,?,?,?,?)', [
      14,
      '黄金',
      'asset',
      'other_asset',
      'CNY',
    ])
    run('INSERT INTO categories (id, name, type, asset_type, currency) VALUES (?,?,?,?,?)', [
      15,
      '贷款',
      'asset',
      'loan',
      'CNY',
    ])
    run(
      'INSERT INTO assets (id, category_id, name, currency, quantity, net_value, cost_basis, ledger_id, symbol, quote_source) VALUES (?,?,?,?,?,?,?,?,?,?)',
      [1, 14, '黄金9999', 'CNY', 5, 600, 3000, 1, 'AU9999', 'commodity_cn'],
    )
    run(
      'INSERT INTO assets (id, category_id, name, currency, quantity, net_value, cost_basis, ledger_id, symbol, quote_source) VALUES (?,?,?,?,?,?,?,?,?,?)',
      [2, 14, '黄金T+D', 'CNY', 2, 550, 1100, 1, 'AUTD', ''],
    )
    run(
      'INSERT INTO assets (id, category_id, name, currency, quantity, net_value, cost_basis, ledger_id, symbol, quote_source) VALUES (?,?,?,?,?,?,?,?,?,?)',
      [3, 15, '黄金贷', 'CNY', 1, 1, 1, 1, 'AU9999', 'commodity_cn'],
    )

    const { report } = deriveLocalHoldings()
    expect(report.holdings.length).toBe(2)
    expect(report.holdings.map((h) => h.name)).toEqual(['黄金9999', '黄金T+D'])
    expect(report.holdings[0].current_value).toBe(3000)
  })

  it('clears offline badges when remote data succeeds', () => {
    const reports = readFileSync(
      resolve(process.cwd(), 'src/views-mobile/ReportsMobile.vue'),
      'utf8',
    )
    expect(reports).toContain('localOnly.value = false')
    const holdings = readFileSync(
      resolve(process.cwd(), 'src/views-mobile/HoldingsMobile.vue'),
      'utf8',
    )
    expect(holdings).toContain('approximate.value = false')
    expect(holdings).toContain("saveViewCache('exchange_rates'")
  })

  it('disables plan write buttons and guards handlers when offline', () => {
    const source = readFileSync(resolve(process.cwd(), 'src/views-mobile/PlansMobile.vue'), 'utf8')
    expect(source).toContain('function requireOnline()')
    expect(source.match(/:disabled="!isOnline"/g)?.length).toBeGreaterThanOrEqual(6)
    for (const handler of [
      'handleConfirmDca',
      'handleSkipDca',
      'toggleDcaStatus',
      'handleDeleteDca',
      'handleConfirmCashflow',
      'submitDca',
      'openDcaModal',
    ]) {
      const start = source.indexOf(`function ${handler}`)
      const next = source.indexOf('\nfunction ', start + 1)
      expect(source.slice(start, next === -1 ? source.length : next)).toContain('requireOnline()')
    }
  })

  it('keeps view cache across reload and out of sync_queue', async () => {
    saveViewCache('dca_plans', { list: [1], total: 1 })
    await flushPersist()

    const fresh = await reloadDb()
    const freshCache = await import('@/composables/mobile/useViewCache')
    const cached = freshCache.loadViewCache<{ list: number[] }>('dca_plans')
    expect(cached.data?.list).toEqual([1])
    expect(cached.updatedAt).toBeTruthy()
    expect(fresh.rowsFrom(fresh.query('SELECT * FROM sync_queue')).length).toBe(0)
  })

  it('converts foreign currencies to CNY in deriveLocalHoldings() and aggregateMonthlyReport()', () => {
    seedCategories()
    saveViewCache('exchange_rates', { CNY: 1, USD: 7.2, HKD: 0.9 })

    run(
      'INSERT INTO assets (id, category_id, name, currency, quantity, net_value, cost_basis, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [1, 12, 'A股', 'CNY', 10, 10, 80, 1], // val=100, cost=80, pnl=+20 CNY
    )
    run(
      'INSERT INTO assets (id, category_id, name, currency, quantity, net_value, cost_basis, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [2, 12, '美股', 'USD', 10, 10, 110, 1], // val=100 USD=720, cost=110 USD=792, pnl=-10 USD=-72 CNY
    )
    const { report: holdingsReport } = deriveLocalHoldings()
    expect(holdingsReport.holdings[1]?.current_value).toBe(100)
    expect(holdingsReport.summary.total_market_value).toBeCloseTo(820, 4)
    expect(holdingsReport.summary.total_cost_basis).toBeCloseTo(872, 4)
    expect(holdingsReport.summary.total_floating_pnl).toBeCloseTo(-52, 4)

    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [1, 10, 1, 'expense', 100, 'CNY', '2026-11-10', 1],
    )
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, ledger_id) VALUES (?,?,?,?,?,?,?,?)',
      [2, 10, 2, 'expense', 10, 'USD', '2026-11-10', 1], // 72 CNY
    )
    run('INSERT INTO tags (id, name, color) VALUES (?,?,?)', [21, '跨境', '#fff'])
    run('INSERT INTO expense_tags (expense_id, tag_id, __deleted) VALUES (?,?,0)', [1, 21])
    run('INSERT INTO expense_tags (expense_id, tag_id, __deleted) VALUES (?,?,0)', [2, 21])

    const monthly = aggregateMonthlyReport(2026, 11)
    expect(monthly.total_expense).toBeCloseTo(172, 4)
    expect(monthly.by_category[0]?.amount).toBeCloseTo(172, 4)
    expect(monthly.by_tag[0]?.amount).toBeCloseTo(172, 4)
    expect(monthly.daily_breakdown[0]?.expense).toBeCloseTo(172, 4)
  })
})
