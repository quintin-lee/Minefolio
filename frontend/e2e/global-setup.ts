/**
 * 桌面 E2E 共用鉴权态：对已部署的 nginx 服务用 admin 真实登录。
 * 登录失败则写 mock token（桌面用例会 page.route mock /api 兜底）。
 */
import { chromium, type FullConfig } from '@playwright/test'
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const __dirname = path.dirname(fileURLToPath(import.meta.url))
const AUTH_PATH = path.resolve(__dirname, '.auth.json')
const DESKTOP_URL = process.env.E2E_DESKTOP_URL ?? 'http://127.0.0.1'
const MOBILE_URL = 'http://localhost:5173'

function mockState() {
  return {
    cookies: [],
    origins: [
      { origin: DESKTOP_URL, localStorage: [{ name: 'token', value: 'e2e-mock-token' }] },
      { origin: MOBILE_URL, localStorage: [{ name: 'token', value: 'e2e-mock-token' }] },
    ],
  }
}

export default async function globalSetup(_config: FullConfig) {
  // 在 CI 中只跑 chromium-mobile（见 ci.yml），桌面用例依赖本地已部署服务，
  // 无需尝试远程登录；直接写 mock state 避免无谓的 127.0.0.1 连接与日志噪音。
  if (process.env.CI) {
    fs.writeFileSync(AUTH_PATH, JSON.stringify(mockState()))
    console.log('[globalSetup] CI detected; using mock storageState (desktop project skipped)')
    return
  }

  const browser = await chromium.launch()
  try {
    const page = await browser.newPage()
    // 应用有轮询/SSE 长连接，networkidle 可能永不满足；等待 DOM 即可，
    // 真正的就绪判定由下面的登录表单与 token 等待完成。
    await page.goto(DESKTOP_URL, { waitUntil: 'domcontentloaded', timeout: 20_000 })
    // 等 Vue 渲染出登录表单
    await page.locator('input[placeholder*="用户名"]').waitFor({ timeout: 10_000 })
    if (page.url().includes('/login')) {
      await page.fill('input[placeholder*="用户名"]', 'admin')
      await page.fill('input[placeholder*="密码"]', '12345678')
      await page.getByRole('button', { name: /登录系统/ }).click()
      await page.waitForURL('**/dashboard', { timeout: 15_000 })
    }
    await page.waitForFunction(() => Boolean(localStorage.getItem('token')), null, {
      timeout: 10_000,
    })
    await page.context().storageState({ path: AUTH_PATH })
    console.log('[globalSetup] desktop storageState saved via', DESKTOP_URL)
  } catch (err) {
    fs.writeFileSync(AUTH_PATH, JSON.stringify(mockState()))
    console.log(
      '[globalSetup] desktop login failed; using mock storageState:',
      String(err).slice(0, 200),
    )
  } finally {
    await browser.close()
  }
}
