import { defineConfig, devices } from '@playwright/test'

const MOBILE_URL = 'http://localhost:5173'
// 桌面 E2E 直接打已部署的 nginx 服务（本地 docker compose），
// 通过 globalSetup 用 admin 真实登录，storageState 复用。
const DESKTOP_URL = process.env.E2E_DESKTOP_URL ?? 'http://127.0.0.1'

export default defineConfig({
  testDir: './e2e',
  // e2e-test.spec.ts drives the real setup/login flow against a live backend;
  // keep it as a manual suite until CI provisions one.
  testIgnore: 'e2e-test.spec.ts',
  timeout: 60_000,
  expect: { timeout: 10_000 },
  // Retry a flaky test once in CI so a transient hang/retry does not fail the
  // run; local runs keep retries off to surface failures immediately.
  retries: process.env.CI ? 1 : 0,
  globalSetup: './e2e/global-setup.ts',
  use: {
    baseURL: MOBILE_URL,
    trace: 'retain-on-failure',
    screenshot: 'only-on-failure',
  },
  projects: [
    {
      name: 'chromium-desktop',
      use: {
        ...devices['Desktop Chrome'],
        baseURL: DESKTOP_URL,
        storageState: 'e2e/.auth.json',
      },
      testMatch: /desktop-.*\.spec\.ts$/,
    },
    {
      name: 'chromium-mobile',
      use: {
        ...devices['Desktop Chrome'],
        baseURL: MOBILE_URL,
        viewport: { width: 390, height: 844 },
        storageState: 'e2e/.auth.json',
      },
      testMatch: /mobile-.*\.spec\.ts$/,
    },
  ],
  workers: process.env.CI ? 1 : undefined,
  // 只启动移动端 dev server（离线/本地库用例需要）。桌面用例打已部署服务，无需额外 server。
  webServer: {
    command: 'npm run dev:mobile -- --port 5173 --strictPort',
    url: MOBILE_URL,
    reuseExistingServer: !process.env.CI,
    timeout: 120_000,
  },
})
