import * as echarts from 'echarts/core'
import { LineChart, BarChart, PieChart } from 'echarts/charts'
import {
  GridComponent,
  TooltipComponent,
  LegendComponent,
  TitleComponent,
  DataZoomComponent,
  ToolboxComponent,
} from 'echarts/components'
import { CanvasRenderer } from 'echarts/renderers'
import type { EChartsOption } from 'echarts'

echarts.use([
  LineChart,
  BarChart,
  PieChart,
  GridComponent,
  TooltipComponent,
  LegendComponent,
  TitleComponent,
  DataZoomComponent,
  ToolboxComponent,
  CanvasRenderer,
])

export type { EChartsOption }
export type ECharts = echarts.ECharts

export interface ChartTooltipItem {
  name?: string
  value?: number | string | null
  color?: string
  percent?: number
  dataIndex?: number
  data?: { name?: string; value?: number; pct?: number }
}

export function firstTooltipItem(params: unknown): ChartTooltipItem {
  const raw = Array.isArray(params) ? params[0] : params
  return raw && typeof raw === 'object' ? (raw as ChartTooltipItem) : {}
}

export { echarts }
export default echarts
