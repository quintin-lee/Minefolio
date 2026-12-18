/**
 * 移动端离线同步端到端验证
 * 前置：本地已启动 Vite 移动端开发服务（npm run dev:mobile，端口 5173）。
 * 该用例通过请求拦截模拟断网、恢复与 code:1004 业务冲突，不依赖真实后端数据。
 */
import { test, expect } from '@playwright/test'

const BASE = 'http://localhost:5173'

async function seedAuth(page: import('@playwright/test').Page) {
  await page.addInitScript(() => {
    localStorage.setItem('token', 'e2e-offline-token')
    localStorage.setItem('minefolio_active_ledger_id', '1')
  })
}

async function waitForAppReady(page: import('@playwright/test').Page) {
  // Bootstrap awaits initLocalDb() before mounting and dismissing the splash;
  // wait for that signal so the offline write never races DB initialization.
  await page.locator('#mf-boot-splash').waitFor({ state: 'detached', timeout: 30_000 })
}

async function pendingCount(page: import('@playwright/test').Page): Promise<number> {
  return page.evaluate(async () => {
    const { query } = await import('/src/db/local.ts')
    return (query('SELECT COUNT(*) AS n FROM sync_queue WHERE synced = 0')[0] as any)
      .values[0][0] as number
  })
}

test('断网写入 → 恢复推送 → 409 类业务码冲突 → 保留本地', async ({ page }) => {
  await seedAuth(page)
  let online = false
  let conflictMode = false

  // Default stub for every unhandled API call: a 401 from any boot-time
  // request triggers auth.logout(), which resets the local DB mid-scenario.
  await page.route(
    (url) => url.pathname.startsWith('/api/'),
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { list: [], total: 0 } }),
      }),
  )
  await page.route(
    (url) => url.pathname === '/api/system/status',
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { initialized: true } }),
      }),
  )
  await page.route(
    (url) => url.pathname === '/api/auth/me',
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({
          code: 0,
          message: 'ok',
          data: { id: 1, username: 'e2e-user', role: 'user' },
        }),
      }),
  )

  await page.route(
    (url) => url.pathname === '/api/daily-expenses',
    async (route) => {
      if (!online) return route.abort('failed')
      if (conflictMode) {
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({ code: 1004, message: '资源冲突', data: null }),
        })
      }
      return route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { id: 9001 } }),
      })
    },
  )
  await page.goto(`${BASE}/m/dashboard`)
  await waitForAppReady(page)

  // 断网写入：应落库入队而非失败
  const offlineRes = await page.evaluate(async () => {
    const { offlineApi } = await import('/src/utils/offline-http.ts')
    return offlineApi.post('/daily-expenses', {
      category_id: 1,
      asset_id: 1,
      expense_type: 'expense',
      amount: 12.5,
      currency: 'CNY',
      expense_date: '2026-11-26',
    })
  })
  expect(offlineRes.offline).toBe(true)
  expect(await pendingCount(page)).toBe(1)

  // 恢复网络 + 前后台切换 → 自动推送
  online = true
  await page.evaluate(() => {
    Object.defineProperty(document, 'visibilityState', { value: 'visible', configurable: true })
    document.dispatchEvent(new Event('visibilitychange'))
  })
  await expect.poll(async () => pendingCount(page), { timeout: 10000 }).toBe(0)

  // 制造业务冲突：服务端返回 code:1004。等上一轮 pullRemote 完成后再触发，
  // 否则 syncNow 的并发守卫会直接丢弃本次 visibilitychange。
  conflictMode = true
  await expect
    .poll(
      async () =>
        page.evaluate(async () => {
          const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
          return SyncEngine.getInstance().getState().syncing
        }),
      { timeout: 10000 },
    )
    .toBe(false)
  await page.evaluate(async () => {
    const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
    SyncEngine.getInstance().enqueue('daily_expenses', Date.now(), 'create', {
      category_id: 1,
      asset_id: 1,
      expense_type: 'expense',
      amount: 99,
      currency: 'CNY',
      expense_date: '2026-11-26',
    })
    Object.defineProperty(document, 'visibilityState', { value: 'visible', configurable: true })
    document.dispatchEvent(new Event('visibilitychange'))
  })
  await expect
    .poll(
      async () =>
        page.evaluate(async () => {
          const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
          return SyncEngine.getInstance().getConflicts().length
        }),
      { timeout: 10000 },
    )
    .toBe(1)

  // 设置页展示冲突两版差异，手动“保留本地”清除冲突
  // Client-side navigation: a second full reload during an active conflict
  // re-runs the encrypted local-db bootstrap and stalls in headless CI.
  await page.evaluate(() => {
    window.history.pushState({}, '', '/m/settings')
    window.dispatchEvent(new PopStateEvent('popstate'))
  })
  await expect(page.getByText(/同步冲突项/)).toBeVisible()
  // 保留本地会重推队列项；恢复服务端健康状态使重试成功。
  conflictMode = false
  await page.getByRole('button', { name: '保留本地' }).first().click()
  await expect
    .poll(
      async () =>
        page.evaluate(async () => {
          const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
          return SyncEngine.getInstance().getConflicts().length
        }),
      { timeout: 10000 },
    )
    .toBe(0)
})

test('增量同步游标 → 墓碑清理 → truncated 降级全量 → If-Match 冲突采用服务端恢复', async ({
  page,
}) => {
  await seedAuth(page)
  type SyncPhase = 'initial' | 'incremental' | 'truncated' | 'conflict'
  let phase: SyncPhase = 'initial'
  const tombstoneSinceParams: string[] = []
  const expenseUpdatedSinceFlags: Array<string | null> = []
  const putIfMatchHeaders: Array<string | undefined> = []

  await page.route(
    (url) => url.pathname.startsWith('/api/'),
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { list: [], total: 0 } }),
      }),
  )
  await page.route(
    (url) => url.pathname === '/api/system/status',
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { initialized: true } }),
      }),
  )
  await page.route(
    (url) => url.pathname === '/api/auth/me',
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({
          code: 0,
          message: 'ok',
          data: { id: 1, username: 'e2e-user', role: 'user' },
        }),
      }),
  )

  await page.route(
    (url) => url.pathname === '/api/sync/tombstones',
    (route) => {
      const url = new URL(route.request().url())
      tombstoneSinceParams.push(url.searchParams.get('since') ?? '')
      if (phase === 'truncated') {
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({
            code: 0,
            message: 'ok',
            data: {
              server_time: '2026-11-26 11:30:00',
              tombstones: [],
              truncated: true,
              retention_cutoff: '2026-08-28 11:30:00',
            },
          }),
        })
      }
      return route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({
          code: 0,
          message: 'ok',
          data: {
            server_time: '2026-11-26 11:00:00',
            tombstones: [
              { table_name: 'daily_expenses', record_id: 502, deleted_at: '2026-11-26 10:30:00' },
            ],
            truncated: false,
            retention_cutoff: '2026-08-28 11:00:00',
          },
        }),
      })
    },
  )

  await page.route(
    (url) => url.pathname === '/api/daily-expenses',
    (route) => {
      const url = new URL(route.request().url())
      expenseUpdatedSinceFlags.push(url.searchParams.get('updated_since'))
      if (phase === 'initial') {
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({
            code: 0,
            message: 'ok',
            data: {
              list: [
                {
                  id: 501,
                  category_id: 1,
                  asset_id: 1,
                  expense_type: 'expense',
                  amount: 100,
                  currency: 'CNY',
                  expense_date: '2026-11-26',
                  note: 'init-501',
                  updated_at: '2026-11-26 10:00:00',
                },
                {
                  id: 502,
                  category_id: 1,
                  asset_id: 1,
                  expense_type: 'expense',
                  amount: 200,
                  currency: 'CNY',
                  expense_date: '2026-11-26',
                  note: 'init-502',
                  updated_at: '2026-11-26 10:00:00',
                },
              ],
              total: 2,
            },
          }),
        })
      }
      if (phase === 'incremental') {
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({
            code: 0,
            message: 'ok',
            data: {
              list: [
                {
                  id: 501,
                  category_id: 1,
                  asset_id: 1,
                  expense_type: 'expense',
                  amount: 150,
                  currency: 'CNY',
                  expense_date: '2026-11-26',
                  note: 'inc-501',
                  updated_at: '2026-11-26 10:45:00',
                },
              ],
              total: 1,
            },
          }),
        })
      }
      if (phase === 'truncated') {
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({
            code: 0,
            message: 'ok',
            data: {
              list: [
                {
                  id: 501,
                  category_id: 1,
                  asset_id: 1,
                  expense_type: 'expense',
                  amount: 160,
                  currency: 'CNY',
                  expense_date: '2026-11-26',
                  note: 'full-501',
                  updated_at: '2026-11-26 11:20:00',
                },
              ],
              total: 1,
            },
          }),
        })
      }
      return route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({
          code: 0,
          message: 'ok',
          data: {
            list: [
              {
                id: 501,
                category_id: 1,
                asset_id: 1,
                expense_type: 'expense',
                amount: 888,
                currency: 'CNY',
                expense_date: '2026-11-26',
                note: 'remote-v3',
                updated_at: '2026-11-26 12:00:00',
              },
            ],
            total: 1,
          },
        }),
      })
    },
  )

  await page.route(
    (url) => url.pathname === '/api/daily-expenses/501',
    (route) => {
      if (route.request().method() === 'PUT') {
        putIfMatchHeaders.push(route.request().headers()['if-match'])
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({
            code: 1004,
            message: '版本冲突',
            data: {
              remote_payload: {
                id: 501,
                category_id: 1,
                asset_id: 1,
                expense_type: 'expense',
                amount: 888,
                currency: 'CNY',
                expense_date: '2026-11-26',
                note: 'remote-v3',
                updated_at: '2026-11-26 12:00:00',
              },
            },
          }),
        })
      }
      return route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: null }),
      })
    },
  )

  await page.goto(`${BASE}/m/dashboard`)
  await waitForAppReady(page)

  // 1. 触发首次全量拉取，验证 501/502 已落库且写入 lastSyncAt
  await page.evaluate(async () => {
    const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
    await SyncEngine.getInstance().syncNow()
  })
  await expect
    .poll(
      async () =>
        page.evaluate(async () => {
          const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
          const { query, rowsFrom } = await import('/src/db/local.ts')
          const state = SyncEngine.getInstance().getState()
          const ids = rowsFrom(query('SELECT id FROM daily_expenses ORDER BY id ASC')).map((r) =>
            Number(r.id),
          )
          return { syncing: state.syncing, hasCursor: Boolean(state.lastSyncAt), ids }
        }),
      { timeout: 10000 },
    )
    .toEqual({ syncing: false, hasCursor: true, ids: [501, 502] })

  // 2. 增量同步：携带 since 查询墓碑、携带 updated_since 拉取，删除 502、更新 501
  phase = 'incremental'
  const incFlagsStart = expenseUpdatedSinceFlags.length
  await page.evaluate(async () => {
    const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
    await SyncEngine.getInstance().syncNow()
  })
  expect(tombstoneSinceParams.length).toBeGreaterThanOrEqual(1)
  expect(tombstoneSinceParams[0]).not.toBe('')
  expect(expenseUpdatedSinceFlags.slice(incFlagsStart).some((v) => Boolean(v))).toBe(true)

  const afterInc = await page.evaluate(async () => {
    const { query, rowsFrom } = await import('/src/db/local.ts')
    return rowsFrom(query('SELECT id, amount, note FROM daily_expenses ORDER BY id ASC'))
  })
  expect(afterInc).toEqual([{ id: 501, amount: 150, note: 'inc-501' }])

  // 3. truncated: true 降级全量：植入孤立本地行 503，确认不传 updated_since 且全量差集清理 503
  phase = 'truncated'
  const truncFlagsStart = expenseUpdatedSinceFlags.length
  await page.evaluate(async () => {
    const { run, persist } = await import('/src/db/local.ts')
    const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
    run(
      'INSERT INTO daily_expenses (id, category_id, asset_id, expense_type, amount, currency, expense_date, note, updated_at, __deleted) VALUES (?, 1, 1, ?, 333, ?, ?, ?, ?, 0)',
      [503, 'expense', 'CNY', '2026-11-26', 'stale-503', '2026-11-26 10:00:00'],
    )
    persist()
    await SyncEngine.getInstance().syncNow()
  })
  expect(expenseUpdatedSinceFlags.slice(truncFlagsStart)).toEqual([null])
  const afterTrunc = await page.evaluate(async () => {
    const { query, rowsFrom } = await import('/src/db/local.ts')
    return rowsFrom(query('SELECT id, amount, note FROM daily_expenses ORDER BY id ASC'))
  })
  expect(afterTrunc).toEqual([{ id: 501, amount: 160, note: 'full-501' }])

  // 4. If-Match 乐观锁冲突：推送携带 base_version，1004 返回 remote_payload，采用服务端恢复本地数据
  phase = 'conflict'
  await page.evaluate(async () => {
    const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
    SyncEngine.getInstance().enqueue('daily_expenses', 501, 'update', {
      category_id: 1,
      asset_id: 1,
      expense_type: 'expense',
      amount: 777,
      currency: 'CNY',
      expense_date: '2026-11-26',
      note: 'local-edit',
    })
    await SyncEngine.getInstance().syncNow()
  })
  expect(putIfMatchHeaders).toEqual(['2026-11-26 11:20:00'])

  await expect
    .poll(
      async () =>
        page.evaluate(async () => {
          const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
          return SyncEngine.getInstance().getConflicts().length
        }),
      { timeout: 10000 },
    )
    .toBe(1)

  await page.evaluate(() => {
    window.history.pushState({}, '', '/m/settings')
    window.dispatchEvent(new PopStateEvent('popstate'))
  })
  await expect(page.getByText(/同步冲突项/)).toBeVisible()
  await page.getByRole('button', { name: '采用服务端' }).first().click()

  await expect
    .poll(
      async () =>
        page.evaluate(async () => {
          const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
          return SyncEngine.getInstance().getConflicts().length
        }),
      { timeout: 10000 },
    )
    .toBe(0)

  const afterDiscard = await page.evaluate(async () => {
    const { query, rowsFrom } = await import('/src/db/local.ts')
    return rowsFrom(query('SELECT id, amount, note FROM daily_expenses WHERE id = 501'))
  })
  expect(afterDiscard).toEqual([{ id: 501, amount: 888, note: 'remote-v3' }])
})

test('离线父子创建 → 父项 500 阻塞子项 → 恢复后重映射落库', async ({ page }) => {
  await seedAuth(page)
  let serverPhase: 'offline' | 'parent_500' | 'healthy' = 'offline'
  const postedExpenses: Array<Record<string, unknown>> = []

  await page.route(
    (url) => url.pathname.startsWith('/api/'),
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { list: [], total: 0 } }),
      }),
  )
  await page.route(
    (url) => url.pathname === '/api/system/status',
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { initialized: true } }),
      }),
  )
  await page.route(
    (url) => url.pathname === '/api/auth/me',
    (route) =>
      route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({
          code: 0,
          message: 'ok',
          data: { id: 1, username: 'e2e-user', role: 'user' },
        }),
      }),
  )
  await page.route(
    (url) => url.pathname === '/api/assets',
    (route) => {
      if (route.request().method() !== 'POST') {
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({ code: 0, message: 'ok', data: { list: [], total: 0 } }),
        })
      }
      if (serverPhase === 'offline') return route.abort('failed')
      if (serverPhase === 'parent_500') {
        return route.fulfill({
          status: 500,
          contentType: 'application/json',
          body: JSON.stringify({ code: 500, message: 'internal error' }),
        })
      }
      return route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { id: 9101 } }),
      })
    },
  )
  await page.route(
    (url) => url.pathname === '/api/daily-expenses',
    (route) => {
      if (route.request().method() !== 'POST') {
        return route.fulfill({
          status: 200,
          contentType: 'application/json',
          body: JSON.stringify({ code: 0, message: 'ok', data: { list: [], total: 0 } }),
        })
      }
      if (serverPhase === 'offline') return route.abort('failed')
      postedExpenses.push(JSON.parse(route.request().postData() || '{}'))
      return route.fulfill({
        status: 200,
        contentType: 'application/json',
        body: JSON.stringify({ code: 0, message: 'ok', data: { id: 9201 } }),
      })
    },
  )

  await page.goto(`${BASE}/m/dashboard`)
  await waitForAppReady(page)

  // Wait for any initial boot sync to settle
  await expect
    .poll(
      async () =>
        page.evaluate(async () => {
          const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
          return SyncEngine.getInstance().getState().syncing
        }),
      { timeout: 10000 },
    )
    .toBe(false)

  // 1. 断网先后创建父资产 + 子支出，确认分配负临时 ID 且均进入队列
  const createdIds = await page.evaluate(async () => {
    const { offlineApi } = await import('/src/utils/offline-http.ts')
    const parent = await offlineApi.post('/assets', {
      name: 'E2E 离线钱包',
      category_id: 1,
      currency: 'CNY',
    })
    const child = await offlineApi.post('/daily-expenses', {
      category_id: 1,
      asset_id: parent.id,
      expense_type: 'expense',
      amount: 66.5,
      currency: 'CNY',
      expense_date: '2026-11-26',
    })
    return { parentId: Number(parent.id), childId: Number(child.id) }
  })
  expect(createdIds.parentId).toBeLessThan(0)
  expect(createdIds.childId).toBeLessThan(0)
  expect(await pendingCount(page)).toBe(2)

  // 2. 服务端对父资产返回 500：子支出绝对不能发起 POST，且双方本地行保留
  serverPhase = 'parent_500'
  await page.evaluate(async () => {
    const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
    await SyncEngine.getInstance().syncNow()
  })
  expect(postedExpenses.length).toBe(0)
  expect(await pendingCount(page)).toBe(2)

  // 3. 服务端恢复正常：父项拿回 9101，子项 remap 后携带 asset_id=9101 成功落库
  serverPhase = 'healthy'
  await page.evaluate(async () => {
    const { SyncEngine } = await import('/src/sync/SyncEngine.ts')
    await SyncEngine.getInstance().syncNow()
  })
  expect(await pendingCount(page)).toBe(0)
  expect(postedExpenses.length).toBe(1)
  expect(postedExpenses[0]?.asset_id).toBe(9101)

  const localExpense = await page.evaluate(async () => {
    const { query, rowsFrom } = await import('/src/db/local.ts')
    return rowsFrom(query('SELECT id, asset_id FROM daily_expenses WHERE id = 9201'))
  })
  expect(localExpense).toEqual([{ id: 9201, asset_id: 9101 }])
})
