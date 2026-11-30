/**
 * 桌面端页面加载冒烟：针对已部署服务（真实后端），验证各主要视图渲染正常。
 * globalSetup 已用 admin 登录并保存 storageState。
 */
import { test, expect } from '@playwright/test'

const routes = [
  ['仪表盘', '/dashboard'],
  ['资产', '/assets'],
  ['持仓', '/holdings'],
  ['交易', '/transactions'],
  ['收支', '/daily-expenses'],
  ['分类', '/categories'],
  ['报表', '/reports'],
  ['行情中心', '/market'],
  ['定时任务', '/scheduler'],
  ['AI 助手', '/chat'],
  ['技能库', '/skills'],
  ['设置', '/settings'],
]

for (const [name, path] of routes) {
  test(`桌面视图 ${name} 正常渲染`, async ({ page }) => {
    const errors: string[] = []
    page.on('pageerror', (e) => errors.push(e.message))
    await page.goto(path)
    await expect(page).toHaveTitle(/Minefolio/)
    await expect(page.locator('body')).not.toBeEmpty()
    expect(errors, `page errors on ${path}`).toEqual([])
  })
}
