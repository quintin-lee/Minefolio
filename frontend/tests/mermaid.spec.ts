import { describe, it, expect } from 'vitest'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import {
  detectDiagramType,
  sanitizeMermaid,
  sanitizeMermaidSvg,
  getMermaidThemeVariables,
  getMermaidThemeCss,
} from '@/utils/mermaid'

describe('Mermaid utilities & theming', () => {
  describe('detectDiagramType', () => {
    it('detects flowchart, pie, sequence, state, class, and er diagrams', () => {
      expect(detectDiagramType('flowchart TD\n  A --> B').type).toBe('flowchart')
      expect(detectDiagramType('graph LR\n  A --> B').type).toBe('flowchart')
      expect(detectDiagramType('pie title 资产配置\n  "股票": 60').type).toBe('pie')
      expect(detectDiagramType('sequenceDiagram\n  Alice->>Bob: Hello').type).toBe('sequence')
      expect(detectDiagramType('classDiagram\n  class BankAccount').type).toBe('class')
      expect(detectDiagramType('stateDiagram-v2\n  [*] --> Still').type).toBe('state')
      expect(detectDiagramType('erDiagram\n  USER ||--o{ ORDER : places').type).toBe('er')
      expect(detectDiagramType('gitGraph\n  commit').type).toBe('git')
      expect(detectDiagramType('mindmap\n  root((中心))').type).toBe('mindmap')
    })
  })

  describe('sanitizeMermaid', () => {
    it('strips markdown code blocks', () => {
      const input = '```mermaid\nflowchart TD\nA --> B\n```'
      expect(sanitizeMermaid(input)).toBe('flowchart TD\nA --> B')
    })

    it('fixes unquoted brackets containing parentheses in Chinese node labels', () => {
      const input = 'flowchart TD\n  A[应急金 (3-6月)] --> B'
      expect(sanitizeMermaid(input)).toBe('flowchart TD\n  A["应急金 (3-6月)"] --> B')
    })
  })

  describe('sanitizeMermaidSvg', () => {
    it('preserves foreignObject and style tags while stripping dangerous scripts', () => {
      const svg =
        '<svg><style>.node{fill:#fff;}</style><foreignObject><div>Label</div></foreignObject><script>alert(1)</script></svg>'
      const sanitized = sanitizeMermaidSvg(svg)
      expect(sanitized).toContain('<style>')
      expect(sanitized.toLowerCase()).toContain('<foreignobject')
      expect(sanitized).not.toContain('<script')
    })

    it('strips image tags and xlink:href external URLs', () => {
      const svg =
        '<svg><image xlink:href="https://evil.test/x" /><image href="https://evil.test/y" /><a xlink:href="https://evil.test/z"><text>ok</text></a></svg>'
      const sanitized = sanitizeMermaidSvg(svg)
      expect(sanitized.toLowerCase()).not.toContain('<image')
      expect(sanitized.toLowerCase()).not.toContain('xlink:href')
      expect(sanitized).not.toContain('evil.test')
    })
  })

  describe('Theme variables & contrast', () => {
    it('provides high contrast theme variables for dark mode', () => {
      const darkVars = getMermaidThemeVariables('dark')
      expect(darkVars.darkMode).toBe(true)
      expect(darkVars.textColor).toBe('#f5f2ec')
      expect(darkVars.nodeTextColor).toBe('#f5f2ec')
      expect(darkVars.pieSectionTextColor).toBe('#ffffff')
      expect(darkVars.pieLegendTextColor).toBe('#f5f2ec')
    })

    it('provides high contrast theme variables for light mode', () => {
      const lightVars = getMermaidThemeVariables('light')
      expect(lightVars.darkMode).toBe(false)
      expect(lightVars.textColor).toBe('#1a1815')
      expect(lightVars.nodeTextColor).toBe('#1a1815')
      expect(lightVars.pieLegendTextColor).toBe('#1a1815')
      expect(lightVars.mainBkg).toBe('#ffffff')
    })
  })

  describe('Theme CSS generation', () => {
    it('generates valid CSS without unclosed braces or .mermaid prefix', () => {
      const darkCss = getMermaidThemeCss('dark')
      expect(darkCss).not.toContain('.mermaid ')
      expect(darkCss).not.toContain('.mermaid.')
      // Verify balanced braces
      const openCount = (darkCss.match(/\{/g) || []).length
      const closeCount = (darkCss.match(/\}/g) || []).length
      expect(openCount).toBe(closeCount)

      // Verify paint-order for contrast
      expect(darkCss).toContain('paint-order: stroke fill')
      expect(darkCss).toContain('.slice text')
      expect(darkCss).toContain('.edgeLabel')
      expect(darkCss).toContain('.messageText')

      // Verify domain-specific diagram types have explicit high-contrast rules
      expect(darkCss).toContain('.classGroup rect')
      expect(darkCss).toContain('.classGroup text')
      expect(darkCss).toContain('.statediagram-state rect')
      expect(darkCss).toContain('.statediagram-state text')
      expect(darkCss).toContain('.er.entityBox')
      expect(darkCss).toContain('.er.attributeLabelOdd')
      expect(darkCss).toContain('.branch-label text')
      expect(darkCss).toContain('.labelBox')
      expect(darkCss).toContain('.labelText')
    })

    it('generates light theme CSS with dark text and light surface strokes', () => {
      const lightCss = getMermaidThemeCss('light')
      const openCount = (lightCss.match(/\{/g) || []).length
      const closeCount = (lightCss.match(/\}/g) || []).length
      expect(openCount).toBe(closeCount)

      expect(lightCss).toContain('#1a1815')
      expect(lightCss).toContain('paint-order: stroke fill')
      expect(lightCss).toContain('.classGroup rect')
      expect(lightCss).toContain('.statediagram-state rect')
      expect(lightCss).toContain('.er.entityBox')
    })
  })

  describe('audit regression: securityLevel strict + XSS strip', () => {
    it('mermaid.ts enforces securityLevel strict and strips XSS payloads in sanitizeMermaidSvg', () => {
      const src = readFileSync(resolve(process.cwd(), 'src/utils/mermaid.ts'), 'utf8')
      expect(src).not.toMatch(/securityLevel:\s*['"]loose['"]/)
      expect(src).toMatch(/securityLevel:\s*['"]strict['"]/)
      expect(src).not.toMatch(/HTML_INTEGRATION_POINTS/)

      const dirty =
        '<svg><style>.n{fill:red}</style><foreignObject><div><img src="x" onerror="alert(1)">Hello</div></foreignObject><script>alert(2)</script></svg>'
      const clean = sanitizeMermaidSvg(dirty)
      expect(clean).not.toContain('onerror')
      expect(clean).not.toContain('<script')
      expect(clean).toContain('<style>')
      expect(clean.toLowerCase()).toContain('<foreignobject')
    })
  })
})
