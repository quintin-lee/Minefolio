import { describe, expect, it } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

const settingsSource = readFileSync(resolve(process.cwd(), 'src/views/Settings.vue'), 'utf8')

describe('Settings layout', () => {
  it('allows AI settings content to scroll when the MCP panel exceeds the viewport', () => {
    expect(settingsSource).toMatch(
      /\.settings-tabs :deep\(\.el-tab-pane\)\s*{[^}]*overflow-y:\s*auto;/s,
    )
    expect(settingsSource).toMatch(
      /\.settings-tabs :deep\(\.el-tabs__content\)\s*{[^}]*min-height:\s*0;[^}]*height:\s*100%;[^}]*overflow:\s*hidden;/s,
    )
  })

  it('switches tab position responsively and unlocks scrolling below 768px', () => {
    expect(settingsSource).toContain(':tab-position="tabPosition"')
    expect(settingsSource).toContain("window.innerWidth < 900 ? 'top' : 'left'")
    expect(settingsSource).toMatch(
      /@media\s*\(max-width:\s*768px\)\s*\{[\s\S]*?\.settings-page\s*\{[^}]*height:\s*auto;[^}]*overflow:\s*visible;/s,
    )
  })
})

describe('Admin-only settings tabs', () => {
  it('hides the AI configuration tab from non-admin users', () => {
    expect(settingsSource).toContain('<el-tab-pane v-if="auth.isAdmin" name="ai" lazy>')
  })

  it('hides the database backup tab from non-admin users', () => {
    expect(settingsSource).toContain('<el-tab-pane v-if="auth.isAdmin" name="backup" lazy>')
  })

  it('keeps the user management tab admin-only', () => {
    expect(settingsSource).toContain('<el-tab-pane v-if="auth.isAdmin" name="users" lazy>')
  })

  it('guards admin tabs on deep links and on role revocation', () => {
    // 非管理员通过 ?tab=ai / ?tab=backup / ?tab=users 深链接进入时回退到 profile
    expect(settingsSource).toContain("new Set(['ai', 'users', 'backup'])")
    expect(settingsSource).toContain('!ADMIN_TABS.has(rawTab) || auth.isAdmin')
    // 会话中角色被撤销时离开已隐藏的 tab，避免空白内容
    expect(settingsSource).toMatch(/watch\(\s*\(\) => auth\.isAdmin/)
    expect(settingsSource).toContain('if (!isAdmin && ADMIN_TABS.has(activeTab.value))')
  })
})
