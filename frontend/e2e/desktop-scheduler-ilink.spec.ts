/**
 * 定时任务页 iLink 通道：针对已部署服务，验证通道弹窗能打开且包含 iLink 选项，
 * 并在 mock 测试接口下验证"发送测试消息"闭环。
 */
import { test, expect } from '@playwright/test'

test('定时任务页展示 iLink 通道并能打开配置', async ({ page }) => {
  await page.goto('/scheduler')
  await expect(page).toHaveTitle(/Minefolio/)
  await expect(page.getByText(/微信推送通道|微信 iLink 机器人/).first()).toBeVisible({
    timeout: 10_000,
  })

  await page.getByRole('button', { name: /微信推送通道/ }).click()
  const dialog = page.getByRole('dialog')
  await expect(dialog).toBeVisible()
  await expect(dialog.getByText(/个人微信推送通道配置/)).toBeVisible()

  // iLink 选项存在（弹窗内 radio 文案为「微信 iLink」）
  await expect(dialog.getByText(/微信 iLink/).first()).toBeVisible()
})

test('通道配置弹窗发送测试消息闭环（mock）', async ({ page }) => {
  let tested = false
  // 全新部署的通道尚未配置：弹窗默认 serverchan 且无 SendKey，
  // handleTest 的前置校验会直接拦下点击。mock GET 返回一个"已配置密钥"的通道，
  // 使校验通过；同时 mock PUT，避免 handleTest 的自动保存打到真实 API。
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
  await page.getByRole('button', { name: /微信推送通道/ }).click()
  const dialog = page.getByRole('dialog')
  await expect(dialog).toBeVisible()
  await dialog.getByRole('button', { name: /发送测试消息/ }).click()
  await expect.poll(() => tested).toBe(true)
})
