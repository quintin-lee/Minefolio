import { describe, it, expect } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

describe('SPA route vs build output directory', () => {
  it('emits hashed bundles outside /assets so /assets routes survive a refresh', () => {
    const vite = readFileSync(resolve(process.cwd(), 'vite.config.ts'), 'utf8')
    expect(vite).toMatch(/assetsDir:\s*'static'/)
    const nginx = readFileSync(resolve(process.cwd(), '../nginx/minefolio.docker.conf'), 'utf8')
    expect(nginx).toMatch(/location \/static\/ \{/)
    expect(nginx).not.toMatch(/location \/assets\/ \{/)
  })
})
