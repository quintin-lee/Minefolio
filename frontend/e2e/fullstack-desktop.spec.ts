/**
 * 全栈真实后端桌面端 E2E 测试：
 * 针对临时 SQLite 启动的真实 C23 后端 + Vite 桌面端，验证：
 *   1. 首次初始化 (/setup) 与登录态建立
 *   2. 资产创建 + 刷新页面后持久化
 *   3. 日常收支记账 + 关联资产余额联动 + 刷新持久化
 *   4. 核心桌面路由真实后端无报错加载
 */
import { test, expect, type Page } from '@playwright/test'

test.describe.configure({ mode: 'serial' })

const ADMIN_USER = process.env.E2E_ADMIN_USER || 'e2e_admin'
const ADMIN_PASS = process.env.E2E_ADMIN_PASSWORD || 'E2ePass123!'
const ASSET_NAME = 'E2E全栈现金'
const EXPENSE_NOTE = 'E2E咖啡'

let savedStorageState: Awaited<ReturnType<Page['context']['storageState']>> | null = null

async function expandDefaultAccountIfCollapsed(page: Page) {
  const row = page.locator('.asset-row', { hasText: ASSET_NAME })
  if (!(await row.isVisible().catch(() => false))) {
    await page.locator('.account-group-header', { hasText: '默认账户' }).first().click()
  }
}

test.describe('Full-stack Desktop E2E (Real C23 Backend)', () => {
  test('1. 首次初始化并建立真实鉴权态', async ({ page }) => {
    const errors: string[] = []
    page.on('pageerror', (e) => errors.push(e.message))

    await page.goto('/')
    await expect(page).toHaveTitle(/Minefolio/)
    await page.waitForURL(/\/(setup|login|dashboard)/, { timeout: 20_000 })

    if (page.url().includes('/setup')) {
      await page.fill('input[placeholder*="管理员用户名"]', ADMIN_USER)
      await page.fill('input[placeholder*="至少 6 位"]', ADMIN_PASS)
      await page.fill('input[placeholder*="再次输入密码"]', ADMIN_PASS)
      await page.getByRole('button', { name: /完成初始化并登录/ }).click()
      await page.waitForURL(/\/(dashboard|login)/, { timeout: 20_000 })
    }

    if (page.url().includes('/login')) {
      await page.fill('input[placeholder*="用户名"]', ADMIN_USER)
      await page.fill('input[placeholder*="密码"]', ADMIN_PASS)
      await page.getByRole('button', { name: /登录系统/ }).click()
      await page.waitForURL('**/dashboard', { timeout: 20_000 })
    }

    await expect(page).toHaveURL(/\/dashboard/)
    await page.waitForFunction(() => Boolean(localStorage.getItem('token')), null, {
      timeout: 10_000,
    })

    savedStorageState = await page.context().storageState()
    expect(errors).toEqual([])
  })

  test('2. 创建资产并在刷新后从 SQLite 持久化恢复', async ({ browser }) => {
    expect(savedStorageState).not.toBeNull()
    const context = await browser.newContext({ storageState: savedStorageState! })
    const page = await context.newPage()
    const errors: string[] = []
    page.on('pageerror', (e) => errors.push(e.message))

    await page.goto('/assets')
    await page
      .getByRole('button', { name: /新增资产/ })
      .first()
      .click()

    const dialog = page.getByRole('dialog')
    await expect(dialog).toBeVisible()

    // 必填校验：空表单提交不应关闭弹窗
    await dialog.getByRole('button', { name: /保存资产/ }).click()
    await expect(dialog).toBeVisible()

    // 选择第一个资产分类（流动资产 -> 现金账户）
    await dialog.locator('.el-cascader').click()
    await page.getByRole('menuitem', { name: '流动资产' }).click()
    await page.getByRole('menuitem', { name: '现金账户' }).locator('.el-radio').click()
    await dialog.getByRole('heading', { name: '新增资产' }).click()

    await dialog.locator('input[placeholder*="招商银行卡"]').fill(ASSET_NAME)
    await dialog.locator('.el-form-item', { hasText: '当前价值' }).locator('input').fill('1234.50')

    await dialog.getByRole('button', { name: /保存资产/ }).click()
    await expect(dialog).toBeHidden({ timeout: 15_000 })

    await expandDefaultAccountIfCollapsed(page)
    await expect(page.locator('.asset-row', { hasText: ASSET_NAME })).toBeVisible()

    // 刷新页面验证后端真实持久化
    await page.reload()
    await expandDefaultAccountIfCollapsed(page)
    const persistedRow = page.locator('.asset-row', { hasText: ASSET_NAME })
    await expect(persistedRow).toBeVisible({ timeout: 15_000 })
    await expect(persistedRow).toContainText('1,234.50')

    expect(errors).toEqual([])
    await context.close()
  })

  test('3. 创建日常收支并与资产余额实时联动及持久化', async ({ browser }) => {
    expect(savedStorageState).not.toBeNull()
    const context = await browser.newContext({ storageState: savedStorageState! })
    const page = await context.newPage()
    const errors: string[] = []
    page.on('pageerror', (e) => errors.push(e.message))

    await page.goto('/daily-expenses')
    await page
      .getByRole('button', { name: /新增记录/ })
      .first()
      .click()

    const dialog = page.getByRole('dialog')
    await expect(dialog).toBeVisible()

    // 选择支出分类（checkStrictly 勾选单选框并点击弹窗标题收起级联弹层）
    await dialog.locator('.el-cascader').click()
    await page.locator('.el-cascader-menu').first().locator('.el-radio').first().click()
    await dialog.getByRole('heading', { name: '新增收支' }).click()

    // 选择关联资产
    await dialog.locator('.el-form-item', { hasText: '关联资产' }).locator('.el-select').click()
    await page.locator('.el-select-dropdown__item', { hasText: ASSET_NAME }).first().click()

    await dialog.locator('.el-form-item', { hasText: '金额' }).locator('input').fill('34.50')
    await dialog.locator('textarea[placeholder*="添加备注"]').fill(EXPENSE_NOTE)

    await dialog.getByRole('button', { name: /保存记录/ }).click()
    await expect(dialog).toBeHidden({ timeout: 15_000 })

    // 刷新日常收支页验证落库
    await page.reload()
    await expect(page.locator('table', { hasText: EXPENSE_NOTE })).toBeVisible({ timeout: 15_000 })

    // 切回资产页验证关联扣减（1234.50 - 34.50 = 1200.00）
    await page.goto('/assets')
    await expandDefaultAccountIfCollapsed(page)
    const assetRow = page.locator('.asset-row', { hasText: ASSET_NAME })
    await expect(assetRow).toBeVisible({ timeout: 15_000 })
    await expect(assetRow).toContainText('1,200.00')

    expect(errors).toEqual([])
    await context.close()
  })

  test('4. 核心桌面页面真实后端无 5xx 与控制台错误加载', async ({ browser }) => {
    expect(savedStorageState).not.toBeNull()
    const context = await browser.newContext({ storageState: savedStorageState! })
    const page = await context.newPage()
    const pageErrors: string[] = []
    const serverErrors: string[] = []

    page.on('pageerror', (e) => pageErrors.push(e.message))
    page.on('response', (res) => {
      if (res.status() >= 500) {
        serverErrors.push(`${res.status()} ${res.url()}`)
      }
    })

    const allPrimaryRoutes = [
      '/dashboard',
      '/assets',
      '/holdings',
      '/transactions',
      '/daily-expenses',
      '/plans',
      '/categories',
      '/reports',
      '/market',
      '/scheduler',
      '/audit-logs',
      '/settings',
      '/chat',
      '/skills',
      '/mcp',
      '/news',
      '/notifications',
      '/ai-traces',
    ]

    for (const route of allPrimaryRoutes) {
      await page.goto(route)
      await expect(page).toHaveTitle(/Minefolio/)
      await expect(page.locator('body')).not.toBeEmpty()
    }

    expect(pageErrors).toEqual([])
    expect(serverErrors).toEqual([])
    await context.close()
  })

  test('5. 未登录拦截重定向与 404 未知路由安全兜底', async ({ browser }) => {
    // 匿名上下文访问受保护路由应重定向至 /login
    const anonCtx = await browser.newContext()
    const anonPage = await anonCtx.newPage()
    const anonErrors: string[] = []
    anonPage.on('pageerror', (e) => anonErrors.push(e.message))

    await anonPage.goto('/assets')
    await anonPage.waitForURL(/\/login/, { timeout: 15_000 })
    expect(anonErrors).toEqual([])
    await anonCtx.close()

    // 已登录上下文访问未知路由应正常渲染 404 兜底页且无异常
    expect(savedStorageState).not.toBeNull()
    const authCtx = await browser.newContext({ storageState: savedStorageState! })
    const authPage = await authCtx.newPage()
    const authErrors: string[] = []
    authPage.on('pageerror', (e) => authErrors.push(e.message))

    await authPage.goto('/nonexistent-e2e-route-404')
    await expect(authPage).toHaveTitle(/Minefolio/)
    await expect(authPage.locator('body')).not.toBeEmpty()
    await expect(authPage.getByText(/404|未找到|不存在/).first()).toBeVisible({ timeout: 10_000 })
    expect(authErrors).toEqual([])
    await authCtx.close()
  })
})
