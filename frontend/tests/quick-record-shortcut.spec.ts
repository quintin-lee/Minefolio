import { describe, it, expect } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

describe('Layout.vue quick-record shortcut & nested asset routes', () => {
  it('guards quick-record shortcut against modifier keys and highlights nested asset routes', () => {
    const src = readFileSync(resolve(process.cwd(), 'src/views/Layout.vue'), 'utf8')
    expect(src).toMatch(
      /!e\.ctrlKey\s*&&\s*!e\.metaKey\s*&&\s*!e\.altKey\s*&&\s*\(e\.key === 'n'\s*\|\|\s*e\.key === 'N'\)/,
    )
    expect(src).toMatch(/route\.path\.startsWith\('\/assets\/'\)\)\s*return\s*'\/assets'/)
  })
})
