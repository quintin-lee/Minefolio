import { defineConfig, devices } from '@playwright/test'

const BASE_URL = process.env.E2E_FULLSTACK_URL ?? 'http://127.0.0.1:5179'

export default defineConfig({
  testDir: './e2e',
  testMatch: /fullstack-.*\.spec\.ts$/,
  timeout: 60_000,
  expect: { timeout: 15_000 },
  workers: 1,
  use: {
    baseURL: BASE_URL,
    trace: 'retain-on-failure',
    screenshot: 'only-on-failure',
  },
  projects: [
    {
      name: 'chromium-fullstack',
      use: {
        ...devices['Desktop Chrome'],
      },
    },
  ],
})
