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
  },
})
