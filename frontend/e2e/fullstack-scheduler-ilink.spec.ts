/**
 * 全栈桌面端定时任务 iLink 通道 E2E：
 * 针对真实 C23 后端 + Vite 桌面端，验证通道配置弹窗展示微信 iLink 选项，
 * 并在 mock 通道测试接口下验证"发送测试消息"闭环。
 */
import { test, expect, type Page } from '@playwright/test'

const ADMIN_USER = process.env.E2E_ADMIN_USER || 'e2e_admin'
const ADMIN_PASS = process.env.E2E_ADMIN_PASSWORD || 'E2ePass123!'

async function ensureDesktopLoggedIn(page: Page) {
  await page.goto('/')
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

  await page.waitForFunction(() => Boolean(localStorage.getItem('token')), null, {
    timeout: 10_000,
  })
}

test('定时任务页展示 iLink 通道并验证发送测试消息闭环', async ({ page }) => {
  const pageErrors: string[] = []
  page.on('pageerror', (e) => pageErrors.push(e.message))

  await ensureDesktopLoggedIn(page)

  let tested = false
  await page.route('**/api/scheduler/channel', (route) => {
    const configured = {
      code: 0,
      message: 'ok',
      data: {
        channel_type: 'serverchan',
        channel_name: 'E2E 测试通道',
        secret_key_masked: 'SCT********E2E',
        is_active: 1,
      },
    }
    const saved = { code: 0, message: 'ok', data: { message: '配置已保存' } }
    return route.fulfill({
      status: 200,
      contentType: 'application/json',
      body: JSON.stringify(route.request().method() === 'PUT' ? saved : configured),
    })
  })
  await page.route('**/api/scheduler/channel/test', (route) => {
    tested = true
    return route.fulfill({
      status: 200,
      contentType: 'application/json',
      body: JSON.stringify({
        code: 0,
        message: 'ok',
        data: { message: '测试消息已成功发送至您的微信！' },
      }),
    })
  })

  await page.goto('/scheduler')
  await expect(page).toHaveTitle(/Minefolio/)
  await expect(page.getByText(/微信推送通道|微信 iLink 机器人/).first()).toBeVisible({
    timeout: 10_000,
  })

  await page.getByRole('button', { name: /微信推送通道/ }).click()
  const dialog = page.getByRole('dialog')
  await expect(dialog).toBeVisible()
  await expect(dialog.getByText(/个人微信推送通道配置/)).toBeVisible()
  await expect(dialog.getByText(/微信 iLink/).first()).toBeVisible()

  await dialog.getByRole('button', { name: /发送测试消息/ }).click()
  await expect.poll(() => tested).toBe(true)
  expect(pageErrors).toEqual([])
})
