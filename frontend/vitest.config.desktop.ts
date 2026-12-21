import { defineConfig } from 'vitest/config'
import vue from '@vitejs/plugin-vue'
import AutoImport from 'unplugin-auto-import/vite'
import Components from 'unplugin-vue-components/vite'
import { ElementPlusResolver } from 'unplugin-vue-components/resolvers'
import { resolve } from 'path'
import { readFileSync } from 'fs'

const version = JSON.parse(readFileSync(resolve(__dirname, 'package.json'), 'utf-8')).version

export default defineConfig({
  plugins: [
    vue(),
    AutoImport({
      resolvers: [ElementPlusResolver({ importStyle: false })],
      imports: ['vue', 'vue-router', 'pinia', 'vue-i18n'],
      dts: false,
    }),
    Components({
      resolvers: [ElementPlusResolver({ importStyle: false })],
      dts: false,
    }),
  ],
  define: {
    __APP_VERSION__: JSON.stringify(version),
    __IS_MOBILE__: false,
  },
  resolve: {
    alias: { '@': resolve(__dirname, 'src') },
  },
  test: {
    environment: 'jsdom',
    globals: true,
    include: [
      'tests/desktop/**/*.spec.ts',
      'tests/http-interceptor.spec.ts',
      'tests/format.spec.ts',
      'tests/envelope.spec.ts',
      'tests/contracts/**/*.spec.ts',
    ],
    setupFiles: ['tests/setup.ts'],
    reporters: ['default', './tests/support/flaky-reporter.ts'],
    testTimeout: 10000,
    retry: process.env.CI ? 1 : 0,
    coverage: {
      provider: 'v8',
      reporter: ['text', 'lcov'],
      reportsDirectory: 'coverage-desktop',
      // Desktop-specific paths: not covered by the mobile suite (which owns the
      // shared src/** + views-mobile). Measure the desktop views / entry / router
      // so they get a coverage gate of their own.
      include: ['src/views/**/*.{ts,vue}', 'src/main.ts', 'src/router/index.ts'],
      exclude: ['src/**/*.d.ts', 'src/styles/**'],
      // 0% baseline today: no ratchet thresholds yet. CI enforces diff coverage
      // on new/changed lines in these files via scripts/diff_coverage_gate.sh
      // against frontend/coverage-desktop/lcov.info. Ratchet thresholds up as
      // desktop view tests land.
    },
  },
})
