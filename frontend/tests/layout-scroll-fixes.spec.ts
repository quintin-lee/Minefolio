import { describe, it, expect } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { readGlobalCss } from './support/styles'

const read = (rel: string) => readFileSync(resolve(process.cwd(), rel), 'utf-8')

describe('layout and scrolling audit fixes', () => {
  it('compacts sidebar vertical rhythm in Layout.vue so 17 menu items fit cleanly in 900px', () => {
    const layout = read('src/views/Layout.vue') + read('src/styles/layout.css')
    expect(layout).toMatch(/\.logo\s*\{[\s\S]*?height:\s*64px;/)
    expect(layout).toMatch(/\.sidebar-menu\s*\{[\s\S]*?padding:\s*8px 8px;/)
    expect(layout).toMatch(/\.nav-group-label\s*\{[\s\S]*?padding:\s*10px 12px 4px;/)
    expect(layout).toContain('.nav-group-label:first-child')
    expect(layout).toMatch(
      /\.sidebar-menu :deep\(\.el-menu-item\)\s*\{[\s\S]*?height:\s*36px;[\s\S]*?line-height:\s*36px;/,
    )
  })

  it('makes main container scrollbars explicitly visible across Layout.vue and index.css', () => {
    const layout = read('src/views/Layout.vue') + read('src/styles/layout.css')
    expect(layout).toMatch(
      /\.main\s*\{[\s\S]*?overflow-y:\s*auto;[\s\S]*?scrollbar-gutter:\s*stable;[\s\S]*?scrollbar-width:\s*thin;/,
    )

    const css = readGlobalCss()
    expect(css).toMatch(/::-webkit-scrollbar\s*\{[\s\S]*?width:\s*8px;/)
    expect(css).toMatch(/::-webkit-scrollbar-thumb\s*\{[\s\S]*?0\.42/)
  })

  it('eliminates double nested scrolling and duplicate tree-row expansion in Categories.vue', () => {
    const cat = read('src/views/Categories.vue')
    expect(cat).toContain("children: '__no_tree_children__'")
    expect(cat).toContain('height="100%"')
    expect(cat).toContain('class="panel-body-scroll is-table-body"')
    expect(cat).toContain('filteredFlatCategories.length')
    expect(cat).toContain('totalRoots')
    expect(cat).toMatch(/\.panels-scroll-wrapper\s*\{[\s\S]*?overflow:\s*hidden;/)
    expect(cat).toMatch(/\.panel-body-scroll\.is-table-body\s*\{[\s\S]*?overflow:\s*hidden;/)
  })

  it('unlocks natural table flow on Scheduler.vue while pinning pagination on Skills.vue and Mcp.vue', () => {
    const scheduler = read('src/views/Scheduler.vue')
    expect(scheduler).toMatch(/\.scheduler-page\s*\{[\s\S]*?min-height:\s*100%;/)
    expect(scheduler).not.toMatch(
      /\.scheduler-page\s*\{[^}]*height:\s*100%;[^}]*overflow:\s*hidden;/s,
    )
    expect(scheduler).toMatch(/\.table-pagination\s*\{[\s\S]*?flex-shrink:\s*0;/)

    for (const file of ['src/views/Skills.vue', 'src/views/Mcp.vue']) {
      const src = read(file)
      expect(src).toContain('class="grid-scroll-area"')
      expect(src).toContain('class="pagination-bar"')
      expect(src).toMatch(/\.grid-scroll-area\s*\{[\s\S]*?overflow-y:\s*auto;/)
      expect(src).toMatch(/\.pagination-bar\s*\{[\s\S]*?flex-shrink:\s*0;/)
      expect(src).toMatch(/@media \(max-width:\s*768px\)/)
    }
  })

  it('keeps Dashboard.vue as a single scroll level inside Layout .main', () => {
    const dashboard = read('src/views/Dashboard.vue')
    expect(dashboard).not.toMatch(/\.dashboard\s*\{[\s\S]*?overflow:\s*auto;/)
  })

  it('pins pagination outside scroll containers on Assets, AiTraces, AuditLogs, and NewsPulse', () => {
    const assets = read('src/views/Assets.vue')
    expect(assets).toContain('class="account-list-scroll"')
    expect(assets).toMatch(/\.table-container\s*\{[\s\S]*?overflow:\s*hidden;/)
    expect(assets).toMatch(/\.account-list-scroll\s*\{[\s\S]*?overflow-y:\s*auto;/)
    expect(assets).toMatch(/\.pagination-bar\s*\{[\s\S]*?flex-shrink:\s*0;/)

    for (const file of ['src/views/AiTraces.vue', 'src/views/AuditLogs.vue']) {
      const src = read(file)
      expect(src).toContain('class="table-scroll-area"')
      expect(src).toContain('height="100%"')
      expect(src).toMatch(/\.table-container\s*\{[\s\S]*?overflow:\s*hidden;/)
      expect(src).toMatch(
        /\.table-scroll-area\s*\{[\s\S]*?flex:\s*1;[\s\S]*?min-height:\s*0;[\s\S]*?overflow:\s*hidden;/,
      )
      expect(src).toMatch(/\.pagination-bar\s*\{[\s\S]*?flex-shrink:\s*0;/)
    }

    const news = read('src/views/NewsPulse.vue')
    expect(news).toContain('class="reports-scroll-area"')
    expect(news).toMatch(/\.news-page\s*\{[\s\S]*?height:\s*100%;[\s\S]*?overflow:\s*hidden;/)
    expect(news).toMatch(/\.reports-timeline\s*\{[\s\S]*?overflow:\s*hidden;/)
    expect(news).toMatch(/\.reports-scroll-area\s*\{[\s\S]*?overflow-y:\s*auto;/)
    expect(news).toMatch(/\.pagination-bar\s*\{[\s\S]*?flex-shrink:\s*0;/)
  })

  it('pins pagination sticky to viewport bottom outside horizontal table scrollers on natural-flow views', () => {
    const stickyViews: Array<[string, string]> = [
      ['src/views/Transactions.vue', 'pagination-bar'],
      ['src/views/DailyExpenses.vue', 'pagination-bar'],
      ['src/views/Holdings.vue', 'pagination-bar'],
      ['src/views/Plans.vue', 'pagination-bar'],
      ['src/views/Scheduler.vue', 'table-pagination'],
    ]
    for (const [file, pagerCls] of stickyViews) {
      const src = read(file)
      expect(src).toContain('class="table-scroll-x"')
      expect(src).toMatch(/\.table-scroll-x\s*\{[\s\S]*?overflow-x:\s*auto;/)
      expect(src).toMatch(
        new RegExp(
          `\\.${pagerCls}\\s*\\{[\\s\\S]*?position:\\s*sticky;[\\s\\S]*?bottom:\\s*0;[\\s\\S]*?var\\(--mf-table-sticky-bg\\)`,
        ),
      )
    }

    const plans = read('src/views/Plans.vue')
    expect(plans).toMatch(
      /\.custom-tabs\s*:deep\(\.el-tabs__content\)\s*\{[\s\S]*?overflow:\s*visible;/,
    )
  })

  it('pins pagination inside JobLogDrawer, Plans schedule drawer, and settings tables', () => {
    const logDrawer = read('src/components/scheduler/JobLogDrawer.vue')
    expect(logDrawer).toContain('class="logs-table-wrap"')
    expect(logDrawer).toContain('height="100%"')
    expect(logDrawer).toMatch(
      /\.logs-table-wrap\s*\{[\s\S]*?flex:\s*1;[\s\S]*?min-height:\s*0;[\s\S]*?overflow:\s*hidden;/,
    )
    expect(logDrawer).toMatch(/\.pagination-footer\s*\{[\s\S]*?flex-shrink:\s*0;/)

    const plans = read('src/views/Plans.vue')
    expect(plans).toContain('class="schedule-drawer-body"')
    expect(plans).toContain('class="drawer-table-wrap"')
    expect(plans).toContain('class="drawer-pagination"')
    expect(plans).toMatch(/\.drawer-pagination\s*\{[\s\S]*?flex-shrink:\s*0;/)

    const rules = read('src/components/settings/ImportRulesManager.vue')
    expect(rules).toContain('class="rules-table-scroll"')
    expect(rules).toMatch(/\.rules-table-scroll\s*\{[\s\S]*?overflow-y:\s*auto;/)
    expect(rules).toMatch(/\.pagination-bar\s*\{[\s\S]*?flex-shrink:\s*0;/)

    const imBot = read('src/components/settings/ImBotSettings.vue')
    expect(imBot).toContain('class="bindings-table-scroll"')
    expect(imBot).toMatch(
      /\.pagination-bar\s*\{[\s\S]*?position:\s*sticky;[\s\S]*?bottom:\s*0;[\s\S]*?var\(--mf-table-sticky-bg\)/,
    )
  })

  it('uses a balanced 2x2 Bento grid, equal-height chart rows, and responsive pie legend on Dashboard', () => {
    const dashboard =
      read('src/views/Dashboard.vue') +
      '\n' +
      read('src/components/dashboard/DashboardBentoSummary.vue')
    expect(dashboard).toContain('class="dashboard-content"')
    expect(dashboard).toMatch(
      /\.dashboard-content\s*\{[\s\S]*?display:\s*flex;[\s\S]*?flex-direction:\s*column;[\s\S]*?gap:\s*var\(--mf-spacing-md\);/,
    )
    expect(dashboard).toMatch(/\.hero-networth-card\s*\{[\s\S]*?height:\s*100%;/)
    expect(dashboard).toMatch(
      /\.bento-secondary-group\s*\{[\s\S]*?display:\s*grid;[\s\S]*?grid-template-columns:\s*repeat\(2,\s*minmax\(0,\s*1fr\)\);/,
    )
    expect(dashboard).toMatch(/\.charts-row\s*>\s*\.el-col\s*\{[\s\S]*?display:\s*flex;/)
    expect(dashboard).toMatch(/\.chart-card\s*\{[\s\S]*?height:\s*100%;/)
    expect(dashboard).toContain('<QuickRecordDialog v-model="quickRecordVisible"')
    // ConcentrationBadge lives in the Asset Allocation card header rather than under NetWorthChart
    const allocHeaderIdx = dashboard.indexOf('资产配置分布')
    const badgeIdx = dashboard.indexOf('<ConcentrationBadge')
    expect(allocHeaderIdx).toBeGreaterThan(-1)
    expect(badgeIdx).toBeGreaterThan(allocHeaderIdx)

    const pie = read('src/components/AssetBreakdownPie.vue')
    expect(pie).toContain("type: 'scroll'")
    expect(pie).toContain('isCompactLayout')
    expect(pie).toMatch(/\.chart-canvas\s*\{[\s\S]*?position:\s*absolute;[\s\S]*?inset:\s*0;/)

    for (const file of ['src/components/NetWorthChart.vue', 'src/components/YearlyChart.vue']) {
      expect(read(file)).toMatch(
        /\.chart-canvas\s*\{[\s\S]*?position:\s*absolute;[\s\S]*?inset:\s*0;/,
      )
    }

    for (const cls of [
      'nw-chart-wrap',
      'pie-chart-wrap',
      'bottom-panel-body',
      'stream-table-wrap',
    ]) {
      expect(dashboard).toMatch(
        new RegExp(`\\.${cls}\\s*\\{[^}]*height:\\s*\\d+px;[^}]*overflow:\\s*hidden;`, 's'),
      )
      expect(dashboard).not.toMatch(new RegExp(`\\.${cls}\\s*\\{[^}]*flex:\\s*1;`, 's'))
    }

    const skeleton = read('src/components/dashboard/DashboardSkeleton.vue')
    expect(dashboard).toMatch(
      /\.hero-networth-card\s*\{[\s\S]*?box-sizing:\s*border-box;[\s\S]*?height:\s*100%;/,
    )
    expect(dashboard).toMatch(/\.bento-sub-card\s*\{[\s\S]*?box-sizing:\s*border-box;/)
    expect(dashboard).toMatch(/\.chart-card\s*\{[\s\S]*?box-sizing:\s*border-box;/)
    expect(skeleton).toContain('v-for="i in 4"')
    expect(skeleton).toMatch(/\.hero-skeleton-card\s*\{[\s\S]*?box-sizing:\s*border-box;/)
    expect(skeleton).toMatch(/\.chart-skeleton-card\s*\{[\s\S]*?box-sizing:\s*border-box;/)
    expect(skeleton).toMatch(
      /\.secondary-grid\s*\{[\s\S]*?grid-template-columns:\s*repeat\(2,\s*minmax\(0,\s*1fr\)\);/,
    )
    expect(skeleton).toContain('table-rows-placeholder')
  })
})
