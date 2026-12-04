/**
 * @file Mermaid 图表深色/浅色主题变量与内联 SVG 样式构造工具
 */

export type MermaidThemeName = 'dark' | 'light'

/**
 * Standard Chinese & CJK font family stack with dark tech primary fallbacks.
 */
export const CJK_FONT_FAMILY =
  "'Inter', -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, 'PingFang SC', 'Hiragino Sans GB', 'Microsoft YaHei', 'WenQuanYi Micro Hei', 'Noto Sans CJK SC', 'Source Han Sans CN', sans-serif"

/** Theme-agnostic brand palette shared by dark & light modes (Private Wealth muted tones). */
const BRAND_PIE_COLORS = {
  pie1: '#c8a46b',
  pie2: '#3fa37c',
  pie3: '#5b9aa9',
  pie4: '#d97b43',
  pie5: '#9b86b8',
  pie6: '#e05a66',
  pie7: '#9ea35b',
  pie8: '#6e8fa8',
  pie9: '#b87d84',
  pie10: '#8e877b',
  pie11: '#a68452',
  pie12: '#777c39',
}

/**
 * Dark Warm Charcoal + Champagne Gold theme variables.
 */
const DARK_THEME_VARIABLES = {
  darkMode: true,
  background: 'transparent',
  mainBkg: '#181614',
  nodeBorder: '#c8a46b',
  textColor: '#f5f2ec',
  lineColor: '#c8a46b',
  fontSize: '13px',
  fontFamily: CJK_FONT_FAMILY,

  // Flowchart
  nodeTextColor: '#f5f2ec',
  primaryColor: '#1f1b16',
  primaryTextColor: '#f5f2ec',
  primaryBorderColor: '#c8a46b',
  edgeLabelBackground: '#181614',
  clusterBkg: 'rgba(24, 22, 20, 0.85)',
  clusterBorder: 'rgba(200, 164, 107, 0.36)',
  defaultLinkColor: '#c8a46b',
  titleColor: '#c8a46b',

  // Sequence
  actorBkg: '#1f1b16',
  actorBorder: '#c8a46b',
  actorTextColor: '#f5f2ec',
  actorLineColor: '#a68452',
  signalColor: '#c8a46b',
  signalTextColor: '#f5f2ec',
  labelBoxBkgColor: '#1f1b16',
  labelBoxBorderColor: '#c8a46b',
  labelTextColor: '#f5f2ec',
  loopTextColor: '#f5f2ec',
  noteBorderColor: '#a68452',
  noteBkgColor: 'rgba(200, 164, 107, 0.14)',
  noteTextColor: '#f5f2ec',
  activationBorderColor: '#c8a46b',
  activationBkgColor: 'rgba(200, 164, 107, 0.18)',

  // Pie
  ...BRAND_PIE_COLORS,
  pieTitleTextSize: '16px',
  pieTitleTextColor: '#c8a46b',
  pieSectionTextColor: '#ffffff',
  pieLegendTextColor: '#f5f2ec',
  pieStrokeColor: '#181614',
  pieStrokeWidth: '2px',

  // State / Class
  classText: '#f5f2ec',
  stateBkg: '#1f1b16',
  stateLabelColor: '#f5f2ec',
  altBackground: 'rgba(29, 27, 24, 0.88)',

  // Mindmap
  mindmapTextColor: '#f5f2ec',

  // Git
  git0: '#c8a46b',
  git1: '#3fa37c',
  git2: '#5b9aa9',
  git3: '#d97b43',
  gitBranchLabel0: '#c8a46b',
  gitBranchLabel1: '#3fa37c',
  gitBranchLabel2: '#5b9aa9',
  gitBranchLabel3: '#d97b43',

  // Quadrant
  quadrant1Fill: 'rgba(200, 164, 107, 0.12)',
  quadrant2Fill: 'rgba(155, 134, 184, 0.12)',
  quadrant3Fill: 'rgba(217, 123, 67, 0.12)',
  quadrant4Fill: 'rgba(63, 163, 124, 0.12)',
  quadrant1TextFill: '#c8a46b',
  quadrant2TextFill: '#b5a3cf',
  quadrant3TextFill: '#e08f5e',
  quadrant4TextFill: '#5bbf96',
  quadrantPointFill: '#c8a46b',
  quadrantPointTextFill: '#f5f2ec',
  quadrantXAxisTextFill: '#8e877b',
  quadrantYAxisTextFill: '#8e877b',
}

/**
 * Light Warm Ivory + Brushed Bronze theme variables.
 */
const LIGHT_THEME_VARIABLES = {
  darkMode: false,
  background: 'transparent',
  mainBkg: '#ffffff',
  nodeBorder: '#8c682f',
  textColor: '#1a1815',
  lineColor: '#8c682f',
  fontSize: '13px',
  fontFamily: CJK_FONT_FAMILY,

  // Flowchart
  nodeTextColor: '#1a1815',
  primaryColor: '#faf6ef',
  primaryTextColor: '#1a1815',
  primaryBorderColor: '#8c682f',
  edgeLabelBackground: '#ffffff',
  clusterBkg: 'rgba(240, 237, 230, 0.92)',
  clusterBorder: 'rgba(140, 104, 47, 0.34)',
  defaultLinkColor: '#8c682f',
  titleColor: '#755522',

  // Sequence
  actorBkg: '#faf6ef',
  actorBorder: '#8c682f',
  actorTextColor: '#1a1815',
  actorLineColor: '#8c682f',
  signalColor: '#8c682f',
  signalTextColor: '#1a1815',
  labelBoxBkgColor: '#faf6ef',
  labelBoxBorderColor: '#8c682f',
  labelTextColor: '#1a1815',
  loopTextColor: '#1a1815',
  noteBorderColor: '#745529',
  noteBkgColor: 'rgba(140, 104, 47, 0.08)',
  noteTextColor: '#423e38',
  activationBorderColor: '#8c682f',
  activationBkgColor: 'rgba(140, 104, 47, 0.12)',

  // Pie
  ...BRAND_PIE_COLORS,
  pieTitleTextSize: '16px',
  pieTitleTextColor: '#755522',
  pieSectionTextColor: '#ffffff',
  pieLegendTextColor: '#1a1815',
  pieStrokeColor: '#ffffff',
  pieStrokeWidth: '2px',

  // State / Class
  classText: '#1a1815',
  stateBkg: '#faf6ef',
  stateLabelColor: '#1a1815',
  altBackground: 'rgba(240, 237, 230, 0.9)',

  // Mindmap
  mindmapTextColor: '#1a1815',

  // Git
  git0: '#8c682f',
  git1: '#247d5b',
  git2: '#397485',
  git3: '#c86428',
  gitBranchLabel0: '#8c682f',
  gitBranchLabel1: '#247d5b',
  gitBranchLabel2: '#397485',
  gitBranchLabel3: '#c86428',

  // Quadrant
  quadrant1Fill: 'rgba(140, 104, 47, 0.08)',
  quadrant2Fill: 'rgba(118, 97, 150, 0.08)',
  quadrant3Fill: 'rgba(200, 100, 40, 0.08)',
  quadrant4Fill: 'rgba(36, 125, 91, 0.08)',
  quadrant1TextFill: '#755522',
  quadrant2TextFill: '#5d4b78',
  quadrant3TextFill: '#a6511f',
  quadrant4TextFill: '#1d664a',
  quadrantPointFill: '#8c682f',
  quadrantPointTextFill: '#1a1815',
  quadrantXAxisTextFill: '#787166',
  quadrantYAxisTextFill: '#787166',
}

const THEME_VARIABLES: Record<MermaidThemeName, typeof DARK_THEME_VARIABLES> = {
  dark: DARK_THEME_VARIABLES,
  light: LIGHT_THEME_VARIABLES,
}

/**
 * Resolve Mermaid theme variables for the given theme name.
 * @param theme 'dark' | 'light' (unknown values fall back to dark)
 */
export function getMermaidThemeVariables(theme: MermaidThemeName): typeof DARK_THEME_VARIABLES {
  return THEME_VARIABLES[theme] ?? DARK_THEME_VARIABLES
}

interface ThemeCssTokens {
  text: string
  textSoft: string
  nodeFill: string
  nodeStroke: string
  nodeStrokeHover: string
  edge: string
  edgeGlow: string
  clusterFill: string
  clusterStroke: string
  clusterText: string
  edgeLabelFill: string
  edgeLabelStroke: string
  edgeLabelText: string
  labelOutline: string
  messageText: string
  noteFill: string
  noteStroke: string
  noteText: string
  titleText: string
  legendText: string
  surfaceShadow: string
}

const DARK_CSS_TOKENS: ThemeCssTokens = {
  text: '#f5f2ec',
  textSoft: '#cfc9be',
  nodeFill: '#1a1815',
  nodeStroke: '#c8a46b',
  nodeStrokeHover: '#d6b680',
  edge: '#c8a46b',
  edgeGlow: 'rgba(200, 164, 107, 0.4)',
  clusterFill: 'rgba(24, 22, 20, 0.72)',
  clusterStroke: 'rgba(200, 164, 107, 0.34)',
  clusterText: '#c8a46b',
  edgeLabelFill: 'rgba(24, 22, 20, 0.96)',
  edgeLabelStroke: 'rgba(200, 164, 107, 0.3)',
  edgeLabelText: '#e8d7b8',
  labelOutline: 'rgba(12, 11, 10, 0.85)',
  messageText: '#cfc9be',
  noteFill: 'rgba(200, 164, 107, 0.14)',
  noteStroke: '#a68452',
  noteText: '#f5f2ec',
  titleText: '#c8a46b',
  legendText: '#cfc9be',
  surfaceShadow: 'rgba(0, 0, 0, 0.45)',
}

const LIGHT_CSS_TOKENS: ThemeCssTokens = {
  text: '#1a1815',
  textSoft: '#423e38',
  nodeFill: '#ffffff',
  nodeStroke: '#8c682f',
  nodeStrokeHover: '#755522',
  edge: '#8c682f',
  edgeGlow: 'rgba(140, 104, 47, 0.3)',
  clusterFill: 'rgba(240, 237, 230, 0.92)',
  clusterStroke: 'rgba(140, 104, 47, 0.3)',
  clusterText: '#755522',
  edgeLabelFill: 'rgba(255, 255, 255, 0.96)',
  edgeLabelStroke: 'rgba(140, 104, 47, 0.28)',
  edgeLabelText: '#5f441a',
  labelOutline: 'rgba(255, 255, 255, 0.92)',
  messageText: '#1a1815',
  noteFill: 'rgba(140, 104, 47, 0.08)',
  noteStroke: '#8c682f',
  noteText: '#423e38',
  titleText: '#755522',
  legendText: '#423e38',
  surfaceShadow: 'rgba(26, 24, 21, 0.08)',
}

const CSS_TOKENS: Record<MermaidThemeName, ThemeCssTokens> = {
  dark: DARK_CSS_TOKENS,
  light: LIGHT_CSS_TOKENS,
}

/**
 * Build Mermaid `themeCSS` for the given theme.
 *
 * Selectors deliberately carry NO `.mermaid` ancestor prefix: themeCSS is
 * injected into a `<style>` tag *inside* the rendered SVG, where no
 * `.mermaid` wrapper exists. Concrete colors (not `var(--mf-*)`) are used so
 * exported SVG/PNG files keep their contrast outside the app DOM.
 */
export function getMermaidThemeCss(theme: MermaidThemeName): string {
  const t = CSS_TOKENS[theme] ?? DARK_CSS_TOKENS
  return `
  /* ── High-Tech Node Cards & Shapes ── */
  .node rect, .node circle, .node ellipse, .node polygon, .node path {
    fill: ${t.nodeFill} !important;
    stroke: ${t.nodeStroke} !important;
    stroke-width: 1.5px !important;
    rx: 8px !important;
    ry: 8px !important;
    transition: stroke 0.2s ease, filter 0.2s ease;
  }
  .node:hover rect, .node:hover circle, .node:hover ellipse, .node:hover polygon {
    stroke: ${t.nodeStrokeHover} !important;
    stroke-width: 2px !important;
    filter: drop-shadow(0 0 10px ${t.edgeGlow});
  }

  /* ── Subgraphs & Clusters (Group Containers) ── */
  .cluster rect {
    fill: ${t.clusterFill} !important;
    stroke: ${t.clusterStroke} !important;
    stroke-width: 1.5px !important;
    stroke-dasharray: 6 4 !important;
    rx: 12px !important;
    ry: 12px !important;
  }
  .cluster-label text, .cluster text, .cluster-label span, .cluster span, .cluster .nodeLabel {
    font-family: ${CJK_FONT_FAMILY} !important;
    fill: ${t.clusterText} !important;
    color: ${t.clusterText} !important;
    font-weight: 700 !important;
    font-size: 13px !important;
    letter-spacing: 0.5px !important;
  }

  /* ── Flowchart Edges & Connector Lines ── */
  .edgePath .path, .edge-thickness-normal, .flowchart-link {
    stroke: ${t.edge} !important;
    stroke-width: 1.8px !important;
    stroke-linecap: round !important;
    stroke-linejoin: round !important;
    opacity: 0.92;
  }
  .edgePath:hover .path {
    stroke: ${t.nodeStrokeHover} !important;
    stroke-width: 2.2px !important;
    filter: drop-shadow(0 0 6px ${t.edgeGlow});
  }
  .marker, marker path, #flowchart-pointEnd, #statediagram-barbEnd, [id^="flowchart-"] {
    fill: ${t.edge} !important;
    stroke: ${t.edge} !important;
  }

  /* ── Edge Labels & Pills ── */
  .edgeLabel {
    background-color: ${t.edgeLabelFill} !important;
    border: 1px solid ${t.edgeLabelStroke} !important;
    border-radius: 4px !important;
    padding: 2px 6px !important;
    color: ${t.edgeLabelText} !important;
    font-size: 11px !important;
    font-weight: 600 !important;
    box-shadow: 0 2px 6px ${t.surfaceShadow};
  }
  .edgeLabel rect {
    fill: ${t.edgeLabelFill} !important;
    stroke: ${t.edgeLabelStroke} !important;
    rx: 4px !important;
    ry: 4px !important;
  }
  .edgeLabel span, .edgeLabel p {
    font-family: ${CJK_FONT_FAMILY} !important;
    color: ${t.edgeLabelText} !important;
    fill: ${t.edgeLabelText} !important;
    font-weight: 600 !important;
  }
  .edgeLabel .label div, .edgeLabel .label span {
    color: ${t.edgeLabelText} !important;
  }

  /* ── Node Labels & Text Typography ── */
  .node text, .node span, .nodeLabel, .label, .label text, text.actor, .actor > tspan, .labelText, .node .label {
    font-family: ${CJK_FONT_FAMILY} !important;
    fill: ${t.text} !important;
    color: ${t.text} !important;
    font-size: 12.5px !important;
    font-weight: 600 !important;
  }
  foreignObject, foreignObject div, foreignObject span, foreignObject p {
    font-family: ${CJK_FONT_FAMILY} !important;
    color: ${t.text} !important;
    text-align: center;
    word-break: break-word;
    line-height: 1.4 !important;
    font-weight: 600 !important;
  }

  /* ── Sequence Diagrams ── */
  .actor {
    fill: ${t.nodeFill} !important;
    stroke: ${t.nodeStroke} !important;
    stroke-width: 1.5px !important;
    rx: 8px !important;
    ry: 8px !important;
  }
  .actor-line {
    stroke: ${t.clusterStroke} !important;
    stroke-dasharray: 4 4 !important;
    stroke-width: 1.5px !important;
  }
  .messageLine0, .messageLine1 {
    stroke: ${t.edge} !important;
    stroke-width: 1.8px !important;
    stroke-linecap: round !important;
    stroke-linejoin: round !important;
  }
  .messageText {
    fill: ${t.messageText} !important;
    font-size: 12px !important;
    font-weight: 600 !important;
  }
  .note {
    fill: ${t.noteFill} !important;
    stroke: ${t.noteStroke} !important;
    stroke-width: 1.2px !important;
    rx: 6px !important;
    ry: 6px !important;
  }
  .noteText {
    fill: ${t.noteText} !important;
    font-size: 11.5px !important;
    font-weight: 600 !important;
  }

  /* ── Mindmap ── */
  .mindmap-node rect, .mindmap-node circle, .mindmap-node path {
    rx: 8px !important;
    ry: 8px !important;
  }

  /* ── Pie & Titles ── */
  .pieTitleText {
    font-family: ${CJK_FONT_FAMILY} !important;
    fill: ${t.titleText} !important;
    font-weight: 700 !important;
    font-size: 16px !important;
  }
  .legend text {
    font-family: ${CJK_FONT_FAMILY} !important;
    fill: ${t.legendText} !important;
    font-size: 12px !important;
    font-weight: 600 !important;
  }
  .slice text {
    font-family: ${CJK_FONT_FAMILY} !important;
    fill: #ffffff !important;
    font-weight: 700 !important;
  }

  /* ── Class Diagrams ── */
  .classGroup rect {
    fill: ${t.nodeFill} !important;
    stroke: ${t.nodeStroke} !important;
    stroke-width: 1.5px !important;
  }
  .classGroup text, .classGroup .label {
    fill: ${t.text} !important;
    color: ${t.text} !important;
  }
  .classGroup .divider {
    stroke: ${t.nodeStroke} !important;
    stroke-width: 1px !important;
  }
  .relation {
    stroke: ${t.edge} !important;
    stroke-width: 1.8px !important;
  }
  .cardinality, .cardinality text {
    fill: ${t.edgeLabelText} !important;
  }

  /* ── State Diagrams ── */
  .statediagram-state rect, .stateGroup rect {
    fill: ${t.nodeFill} !important;
    stroke: ${t.nodeStroke} !important;
    stroke-width: 1.5px !important;
    rx: 8px !important;
    ry: 8px !important;
  }
  .statediagram-state text, .stateGroup text {
    fill: ${t.text} !important;
    color: ${t.text} !important;
  }
  .statediagram-note rect {
    fill: ${t.noteFill} !important;
    stroke: ${t.noteStroke} !important;
  }
  .statediagram-note text {
    fill: ${t.noteText} !important;
  }
  .transition {
    stroke: ${t.edge} !important;
    stroke-width: 1.8px !important;
  }

  /* ── Entity-Relationship Diagrams ── */
  .er.entityBox {
    fill: ${t.nodeFill} !important;
    stroke: ${t.nodeStroke} !important;
    stroke-width: 1.5px !important;
  }
  .er.entityLabel {
    fill: ${t.clusterText} !important;
    font-weight: 700 !important;
  }
  .er.attributeBoxOdd {
    fill: ${t.clusterFill} !important;
    stroke: ${t.clusterStroke} !important;
  }
  .er.attributeBoxEven {
    fill: ${t.nodeFill} !important;
    stroke: ${t.clusterStroke} !important;
  }
  .er.attributeLabelOdd, .er.attributeLabelEven {
    fill: ${t.text} !important;
    font-size: 11.5px !important;
  }
  .er.relationshipLine {
    stroke: ${t.edge} !important;
    stroke-width: 1.8px !important;
  }
  .er.relationshipLabel {
    fill: ${t.edgeLabelText} !important;
  }

  /* ── Git Diagrams ── */
  .branch-label text, .branchLabel {
    fill: ${t.text} !important;
    font-weight: 600 !important;
  }
  .commit-label {
    fill: ${t.text} !important;
    font-weight: 600 !important;
  }
  .commit-label-bkg {
    fill: ${t.edgeLabelFill} !important;
    stroke: ${t.edgeLabelStroke} !important;
  }

  /* ── Sequence Diagram Overrides (Loops & Activation) ── */
  .labelBox {
    fill: ${t.nodeFill} !important;
    stroke: ${t.nodeStroke} !important;
  }
  .labelText {
    fill: ${t.clusterText} !important;
    font-weight: 700 !important;
  }
  .loopText {
    fill: ${t.text} !important;
  }
  .loopLine {
    stroke: ${t.edge} !important;
    stroke-dasharray: 4 4 !important;
  }

  /* ── 强化图表文字可读性（全局描边兜底） ── */
  svg text, .label text, .nodeLabel, .edgeLabel, .cluster-label text,
  .cluster-label .nodeLabel, .pieTitleText, .pieOuterTitleText, .slice text,
  .legend text, .axisLabel text, .tick text, .titleText, .flowchart-label text,
  .messageText, .noteText {
    font-family: ${CJK_FONT_FAMILY} !important;
    paint-order: stroke fill !important;
    stroke: ${t.labelOutline} !important;
    stroke-width: 2.5px !important;
    stroke-linejoin: round !important;
    stroke-linecap: round !important;
  }

  .pieCircle + .slice text, .pieSection + text {
    stroke: ${t.labelOutline} !important;
    stroke-width: 3px !important;
  }

  .edgeLabel .label rect {
    fill: ${t.edgeLabelFill} !important;
    stroke: ${t.edgeLabelStroke} !important;
  }
  .edgeLabel .label text, .edgeLabel div, .edgeLabel span {
    fill: ${t.edgeLabelText} !important;
    color: ${t.edgeLabelText} !important;
    stroke: ${t.edgeLabelFill} !important;
  }
`
}
