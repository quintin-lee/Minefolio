import { describe, expect, it } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

const assetsSource = readFileSync(resolve(process.cwd(), 'src/views/Assets.vue'), 'utf8')
const assetsMobileSource = readFileSync(
  resolve(process.cwd(), 'src/views-mobile/AssetsMobile.vue'),
  'utf8',
)

describe('Assets layout scrolling', () => {
  it('prevents flex children inside scrollable account-list-scroll from shrinking and pins pagination outside the scroll area', () => {
    expect(assetsSource).toMatch(/\.assets-page\s*{[^}]*flex:\s*1;[^}]*min-height:\s*0;/s)
    expect(assetsSource).toMatch(
      /\.table-container\s*{[^}]*overflow:\s*hidden;[^}]*flex:\s*1;[^}]*min-height:\s*0;/s,
    )
    expect(assetsSource).toMatch(
      /\.account-list-scroll\s*{[^}]*flex:\s*1;[^}]*min-height:\s*0;[^}]*overflow-y:\s*auto;/s,
    )
    expect(assetsSource).toMatch(/\.pagination-bar\s*{[^}]*flex-shrink:\s*0;/s)
    expect(assetsSource.indexOf('class="pagination-bar"')).toBeGreaterThan(
      assetsSource.indexOf('class="account-list-scroll"'),
    )
    expect(assetsSource).toMatch(/<\/div>\s*<div v-if="accountTotal > 0" class="pagination-bar">/)
    expect(assetsSource).toMatch(/\.account-group\s*{[^}]*flex-shrink:\s*0;/s)
    expect(assetsSource).toMatch(/\.add-account-cta\s*{[^}]*flex-shrink:\s*0;/s)
    expect(assetsSource).toMatch(/\.empty-state\s*{[^}]*flex-shrink:\s*0;/s)
  })

  it('gives each account asset list its own vertical scrollbar when it grows large', () => {
    expect(assetsSource).toMatch(
      /\.account-group-body\s*{[^}]*max-height:\s*[^;]+;[^}]*overflow-y:\s*auto;/s,
    )
    expect(assetsMobileSource).toMatch(
      /\.account-body\s*{[^}]*max-height:\s*[^;]+;[^}]*overflow-y:\s*auto;/s,
    )
    expect(assetsMobileSource).toMatch(/\.asset-card\s*{[^}]*flex-shrink:\s*0;/s)
  })

  it('switches to page-level scroll below 768px so stacked summary cards do not starve the list', () => {
    expect(assetsSource).toMatch(
      /@media\s*\(max-width:\s*768px\)\s*{[\s\S]*\.assets-page\s*{[^}]*overflow:\s*visible;/s,
    )
    expect(assetsSource).toMatch(
      /@media\s*\(max-width:\s*768px\)\s*{[\s\S]*\.table-container\s*{[^}]*flex:\s*none;[^}]*overflow:\s*visible;/s,
    )
    expect(assetsSource).toMatch(
      /@media\s*\(max-width:\s*768px\)\s*{[\s\S]*\.account-list-scroll\s*{[^}]*flex:\s*none;[^}]*overflow:\s*visible;/s,
    )
  })
})
