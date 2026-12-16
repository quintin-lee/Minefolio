import { describe, it, expect, beforeEach, afterEach } from 'vitest'
import { execFileSync } from 'node:child_process'
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { resolve } from 'node:path'

const FRONTEND_DIR = resolve(import.meta.dirname, '..')
const SCRIPT_PATH = resolve(FRONTEND_DIR, 'scripts/configure-ios-plist.py')
const PACKAGE_JSON_PATH = resolve(FRONTEND_DIR, 'package.json')
const EXPECTED_VERSION = JSON.parse(readFileSync(PACKAGE_JSON_PATH, 'utf-8')).version as string

const SAMPLE_CAPACITOR_PLIST = `<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
\t<key>CFBundleDevelopmentRegion</key>
\t<string>en</string>
\t<key>CFBundleDisplayName</key>
\t<string>App</string>
\t<key>CFBundleIdentifier</key>
\t<string>$(PRODUCT_BUNDLE_IDENTIFIER)</string>
\t<key>CFBundleShortVersionString</key>
\t<string>$(MARKETING_VERSION)</string>
\t<key>CFBundleVersion</key>
\t<string>$(CURRENT_PROJECT_VERSION)</string>
</dict>
</plist>
`

function runPlistScript(args: string[], extraEnv: Record<string, string> = {}) {
  return execFileSync('python3', [SCRIPT_PATH, ...args], {
    encoding: 'utf-8',
    env: {
      ...process.env,
      CAP_ALLOW_LOCAL_NETWORKING: '',
      CAP_ALLOW_CLEARTEXT: '',
      ...extraEnv,
    },
  })
}

describe('configure-ios-plist.py', () => {
  let tmpDir: string
  let plistPath: string

  beforeEach(() => {
    tmpDir = mkdtempSync(resolve(tmpdir(), 'mf-ios-plist-'))
    plistPath = resolve(tmpDir, 'Info.plist')
    writeFileSync(plistPath, SAMPLE_CAPACITOR_PLIST, 'utf-8')
  })

  afterEach(() => {
    rmSync(tmpDir, { recursive: true, force: true })
  })

  it('injects Face ID usage, metadata, version, and strict ATS in default release mode', () => {
    runPlistScript([
      '--plist',
      plistPath,
      '--package-json',
      PACKAGE_JSON_PATH,
      '--build-number',
      '42',
    ])

    const updated = readFileSync(plistPath, 'utf-8')
    expect(updated).toContain('<key>NSFaceIDUsageDescription</key>')
    expect(updated).toContain(
      'Minefolio uses Face ID to verify your identity for passwordless sign-in.',
    )
    expect(updated).toContain('<key>CFBundleDisplayName</key>\n\t<string>Minefolio</string>')
    expect(updated).toContain('<key>ITSAppUsesNonExemptEncryption</key>\n\t<false/>')
    expect(updated).toContain(
      `<key>CFBundleShortVersionString</key>\n\t<string>${EXPECTED_VERSION}</string>`,
    )
    expect(updated).toContain('<key>CFBundleVersion</key>\n\t<string>42</string>')
    expect(updated).not.toContain('NSAllowsArbitraryLoads')
    expect(updated).not.toContain('NSAllowsLocalNetworking')

    const verifyOut = runPlistScript([
      '--plist',
      plistPath,
      '--package-json',
      PACKAGE_JSON_PATH,
      '--verify',
    ])
    expect(verifyOut).toContain('PASS:')
  })

  it('supports explicit local networking opt-in without enabling arbitrary loads', () => {
    runPlistScript([
      '--plist',
      plistPath,
      '--package-json',
      PACKAGE_JSON_PATH,
      '--allow-local-networking',
    ])

    const updated = readFileSync(plistPath, 'utf-8')
    expect(updated).toMatch(/<key>NSAllowsLocalNetworking<\/key>\s*<true\/>/)
    expect(updated).not.toContain('NSAllowsArbitraryLoads')

    const optInVerify = runPlistScript([
      '--plist',
      plistPath,
      '--package-json',
      PACKAGE_JSON_PATH,
      '--allow-local-networking',
      '--verify',
    ])
    expect(optInVerify).toContain('PASS:')

    expect(() =>
      runPlistScript(['--plist', plistPath, '--package-json', PACKAGE_JSON_PATH, '--verify']),
    ).toThrow()
  })

  it('is idempotent and strips local networking when re-run in default release mode', () => {
    runPlistScript([
      '--plist',
      plistPath,
      '--package-json',
      PACKAGE_JSON_PATH,
      '--allow-local-networking',
    ])
    runPlistScript(['--plist', plistPath, '--package-json', PACKAGE_JSON_PATH])

    const updated = readFileSync(plistPath, 'utf-8')
    expect(updated).not.toContain('NSAllowsLocalNetworking')
    expect(updated).not.toContain('NSAppTransportSecurity')

    const verifyOut = runPlistScript([
      '--plist',
      plistPath,
      '--package-json',
      PACKAGE_JSON_PATH,
      '--verify',
    ])
    expect(verifyOut).toContain('PASS:')
  })

  it('rejects an unconfigured Capacitor Info.plist missing Face ID usage and display name', () => {
    expect(() =>
      runPlistScript(['--plist', plistPath, '--package-json', PACKAGE_JSON_PATH, '--verify']),
    ).toThrow()
  })
})
