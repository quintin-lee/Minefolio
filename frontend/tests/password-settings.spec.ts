import { describe, it, expect } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

describe('PasswordSettings', () => {
  it('passes plaintext passwords to auth.changePassword and redirects to /login', async () => {
    const src = readFileSync(
      resolve(process.cwd(), 'src/components/settings/PasswordSettings.vue'),
      'utf8',
    )
    expect(src).not.toMatch(/encryptText/)
    expect(src).toMatch(/auth\.changePassword\(form\.old_password,\s*form\.new_password\)/)
    expect(src).toMatch(/router\.replace\(['"]\/login['"]\)/)
  })
})
