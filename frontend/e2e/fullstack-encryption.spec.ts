/**
 * 全栈接口载荷加密抓包验证 E2E：
 * 针对真实 C23 后端（optional / required 模式），断言：
 *   1. 非豁免 /api/* 请求均携带 X-Enc-* 信封头，请求体与响应体无明文 JSON 泄漏
 *   2. 带 Query 参数的 GET 请求经 X-Enc-Query 传输，URL 无明文敏感参数
 *   3. 绕过前端加密直连未加密接口时，按当前 enc_mode 返回预期状态（optional=200/0，required=1012）
 */
import { test, expect } from '@playwright/test'

const ADMIN_USER = process.env.E2E_ADMIN_USER || 'e2e_admin'
const ADMIN_PASS = process.env.E2E_ADMIN_PASSWORD || 'E2ePass123!'
const SECRET_ASSET_NAME = 'E2E_ENC_WIRE_SECRET'

function isApiRequestUrl(url: string): boolean {
  try {
    return new URL(url).pathname.startsWith('/api/')
  } catch {
    return false
  }
}

function isExemptApiUrl(url: string): boolean {
  try {
    const u = new URL(url)
    return (
      u.pathname === '/api/auth/public-key' ||
      u.pathname.startsWith('/api/auth/oauth/') ||
      u.pathname === '/healthz'
    )
  } catch {
    return false
  }
}

test.describe('Full-stack Wire Payload Encryption', () => {
  test('all non-exempt /api requests and responses are encrypted without plaintext JSON', async ({
    page,
  }) => {
    const encryptedRequests: Array<{
      method: string
      url: string
      headers: Record<string, string>
      postData: string | null
    }> = []
    const encryptedQueryRequests: string[] = []
    const encryptedResponses: Array<{
      url: string
      status: number
      contentType: string
      encVersion: string | undefined
      bodyText: string
    }> = []
    const unencryptedApiCalls: string[] = []
    const pageErrors: string[] = []

    page.on('pageerror', (e) => pageErrors.push(e.message))

    page.on('request', (req) => {
      const url = req.url()
      if (!isApiRequestUrl(url) || req.method() === 'OPTIONS' || isExemptApiUrl(url)) {
        return
      }
      const headers = req.headers()
      if (
        headers['x-enc-version'] !== '1' ||
        !headers['x-enc-kid'] ||
        !headers['x-enc-key'] ||
        !headers['x-enc-ts'] ||
        !headers['x-enc-nonce']
      ) {
        unencryptedApiCalls.push(`${req.method()} ${url}`)
        return
      }
      if (headers['x-enc-query']) {
        encryptedQueryRequests.push(url)
      }
      encryptedRequests.push({
        method: req.method(),
        url,
        headers,
        postData: req.postData(),
      })
    })

    page.on('response', async (res) => {
      const req = res.request()
      const url = res.url()
      if (!isApiRequestUrl(url) || req.method() === 'OPTIONS' || isExemptApiUrl(url)) {
        return
      }
      const resHeaders = res.headers()
      const ct = resHeaders['content-type'] || ''
      let bodyText: string
      try {
        bodyText = await res.text()
      } catch {
        bodyText = ''
      }
      encryptedResponses.push({
        url,
        status: res.status(),
        contentType: ct,
        encVersion: resHeaders['x-enc-version'],
        bodyText,
      })
    })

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

    await expect(page).toHaveURL(/\/dashboard/)

    await page.goto('/assets')
    await page
      .getByRole('button', { name: /新增资产/ })
      .first()
      .click()

    const dialog = page.getByRole('dialog')
    await expect(dialog).toBeVisible()
    await dialog.locator('.el-cascader').click()
    await page.getByRole('menuitem', { name: '流动资产' }).click()
    await page.getByRole('menuitem', { name: '现金账户' }).locator('.el-radio').click()
    await dialog.getByRole('heading', { name: '新增资产' }).click()

    await dialog.locator('input[placeholder*="招商银行卡"]').fill(SECRET_ASSET_NAME)
    await dialog.locator('.el-form-item', { hasText: '当前价值' }).locator('input').fill('888.88')
    await dialog.getByRole('button', { name: /保存资产/ }).click()
    await expect(dialog).toBeHidden({ timeout: 15_000 })

    await page.reload()
    const defaultHeader = page.locator('.account-group-header', { hasText: '默认账户' }).first()
    if (
      !(await page
        .locator('.asset-row', { hasText: SECRET_ASSET_NAME })
        .isVisible()
        .catch(() => false))
    ) {
      await defaultHeader.click()
    }
    await expect(page.locator('.asset-row', { hasText: SECRET_ASSET_NAME })).toBeVisible({
      timeout: 15_000,
    })

    // Trigger query-bearing GET /api/transactions?...
    await page.goto('/transactions')
    await expect(page).toHaveTitle(/Minefolio/)

    expect(pageErrors).toEqual([])
    expect(unencryptedApiCalls).toEqual([])
    expect(encryptedRequests.length).toBeGreaterThan(0)
    expect(encryptedQueryRequests.length).toBeGreaterThan(0)

    for (const qUrl of encryptedQueryRequests) {
      expect(new URL(qUrl).search).toBe('')
    }

    const postRequests = encryptedRequests.filter(
      (r) => r.method === 'POST' && r.postData !== null && r.postData.length > 0,
    )
    expect(postRequests.length).toBeGreaterThan(0)
    for (const req of postRequests) {
      expect(req.headers['content-type']).toContain('application/vnd.minefolio.enc+json')
      expect(req.postData!).not.toContain(ADMIN_PASS)
      expect(req.postData!).not.toContain(SECRET_ASSET_NAME)
      const parsed = JSON.parse(req.postData!) as Record<string, unknown>
      expect(typeof parsed.iv).toBe('string')
      expect(typeof parsed.ct).toBe('string')
    }

    const bodyResponses = encryptedResponses.filter(
      (r) => r.status !== 204 && r.status !== 304 && r.bodyText.trim().length > 0,
    )
    expect(bodyResponses.length).toBeGreaterThan(0)
    for (const res of bodyResponses) {
      expect(res.encVersion).toBe('1')
      expect(res.contentType).toContain('application/vnd.minefolio.enc+json')
      expect(res.bodyText).not.toContain(SECRET_ASSET_NAME)
      expect(res.bodyText).not.toContain('"code":0')
    }

    // Verify direct plaintext /api/system/status obeys configured enc_mode
    const pubRes = await page.request.get('/api/auth/public-key')
    expect(pubRes.ok()).toBe(true)
    const pubJson = (await pubRes.json()) as { data?: { enc_mode?: string } }
    const encMode = pubJson.data?.enc_mode ?? 'optional'

    const plainRes = await page.request.get('/api/system/status')
    const plainJson = (await plainRes.json()) as { code?: number; message?: string }
    if (encMode === 'required') {
      expect(plainJson.code).toBe(1012)
    } else {
      expect(plainRes.status()).toBe(200)
      expect(plainJson.code).toBe(0)
    }
  })
})
