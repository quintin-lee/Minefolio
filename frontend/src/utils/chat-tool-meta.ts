import { maskAmountText } from '@/stores/display-settings'

export const TOOL_META_MAP: Record<string, { label: string; icon: string }> = {
  get_daily_expenses: { label: '查询日常收支', icon: 'ph:receipt-bold' },
  get_expense_by_category: { label: '分类支出统计', icon: 'ph:chart-pie-slice-bold' },
  propose_daily_expense: { label: '拟录入收支记账', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_expense: { label: '确认记账入库', icon: 'ph:check-circle-bold' },
  propose_transfer: { label: '拟生成资金调拨', icon: 'ph:arrows-left-right-bold' },
  confirm_proposed_transfer: { label: '确认转账入库', icon: 'ph:check-circle-bold' },
  get_transactions: { label: '查询交易明细', icon: 'ph:list-dashes-bold' },
  get_expense_trend: { label: '分析支出趋势', icon: 'ph:chart-line-up-bold' },
  get_assets: { label: '获取资产持仓', icon: 'ph:vault-bold' },
  get_asset_detail: { label: '查询资产详情', icon: 'ph:info-bold' },
  get_asset_breakdown: { label: '分析资产结构', icon: 'ph:chart-polar-bold' },
  propose_batch_actions: { label: '批量拟录入交易', icon: 'ph:stack-bold' },
  get_summary: { label: '读取财务全景概况', icon: 'ph:presentation-chart-bold' },
  get_categories: { label: '读取分类字典', icon: 'ph:folder-bold' },
  get_tags: { label: '读取消费标签', icon: 'ph:tag-bold' },
  get_expense_by_tag: { label: '标签支出统计', icon: 'ph:tags-bold' },
  get_ledgers: { label: '读取账本列表', icon: 'ph:books-bold' },
  get_ledger_detail: { label: '查询账本详情', icon: 'ph:book-open-bold' },
  get_accounts: { label: '读取资金账户', icon: 'ph:bank-bold' },
  get_budget_status: { label: '核算预算执行', icon: 'ph:gauge-bold' },
  get_savings_goals: { label: '查询储蓄目标', icon: 'ph:target-bold' },
  get_dca_plans: { label: '查询定投计划', icon: 'ph:calendar-dots-bold' },
  get_cashflow_schedules: { label: '查询现金流计划', icon: 'ph:arrows-clockwise-bold' },
  propose_create_category: { label: '拟创建分类', icon: 'ph:folder-plus-bold' },
  confirm_proposed_category: { label: '确认创建分类', icon: 'ph:check-circle-bold' },
  propose_create_tag: { label: '拟创建标签', icon: 'ph:tag-bold' },
  confirm_proposed_tag: { label: '确认创建标签', icon: 'ph:check-circle-bold' },
  propose_savings_goal: { label: '拟保存储蓄目标', icon: 'ph:target-bold' },
  confirm_proposed_savings_goal: { label: '确认保存目标', icon: 'ph:check-circle-bold' },
  propose_delete_savings_goal: { label: '拟删除储蓄目标', icon: 'ph:trash-bold' },
  confirm_proposed_delete_savings_goal: { label: '确认删除目标', icon: 'ph:trash-bold' },
  propose_transaction: { label: '拟录入资产交易', icon: 'ph:chart-line-up-bold' },
  confirm_proposed_transaction: { label: '确认交易入库', icon: 'ph:check-circle-bold' },
  propose_update_daily_expense: { label: '拟修改收支记录', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_daily_expense: { label: '确认修改收支', icon: 'ph:check-circle-bold' },
  propose_delete_daily_expense: { label: '拟删除收支记录', icon: 'ph:trash-bold' },
  confirm_proposed_delete_daily_expense: { label: '确认删除收支', icon: 'ph:trash-bold' },
  propose_update_transaction: { label: '拟修改资产交易', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_transaction: { label: '确认修改交易', icon: 'ph:check-circle-bold' },
  propose_delete_transaction: { label: '拟删除资产交易', icon: 'ph:trash-bold' },
  confirm_proposed_delete_transaction: { label: '确认删除交易', icon: 'ph:trash-bold' },
  propose_create_asset: { label: '拟新建资产账户', icon: 'ph:wallet-bold' },
  confirm_proposed_create_asset: { label: '确认创建账户', icon: 'ph:check-circle-bold' },
  propose_update_asset: { label: '拟修改资产账户', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_asset: { label: '确认更新账户', icon: 'ph:check-circle-bold' },
  propose_delete_asset: { label: '拟删除资产账户', icon: 'ph:trash-bold' },
  confirm_proposed_delete_asset: { label: '确认删除账户', icon: 'ph:trash-bold' },
  propose_set_budget: { label: '拟设置月度预算', icon: 'ph:gauge-bold' },
  confirm_proposed_set_budget: { label: '确认设置预算', icon: 'ph:check-circle-bold' },
  propose_delete_budget: { label: '拟删除月度预算', icon: 'ph:trash-bold' },
  confirm_proposed_delete_budget: { label: '确认删除预算', icon: 'ph:trash-bold' },
  propose_create_dca_plan: { label: '拟创建定投计划', icon: 'ph:calendar-plus-bold' },
  confirm_proposed_create_dca_plan: { label: '确认创建定投', icon: 'ph:check-circle-bold' },
  propose_update_dca_plan: { label: '拟修改定投计划', icon: 'ph:pencil-simple-line-bold' },
  confirm_proposed_update_dca_plan: { label: '确认更新定投', icon: 'ph:check-circle-bold' },
  propose_toggle_dca_plan: { label: '拟切换定投状态', icon: 'ph:toggle-right-bold' },
  confirm_proposed_toggle_dca_plan: { label: '确认切换定投', icon: 'ph:check-circle-bold' },
  propose_delete_dca_plan: { label: '拟删除定投计划', icon: 'ph:trash-bold' },
  confirm_proposed_delete_dca_plan: { label: '确认删除定投', icon: 'ph:trash-bold' },
  list_user_memories: { label: '读取长期财务记忆', icon: 'ph:brain-bold' },
  save_user_memory: { label: '记住个人财务偏好', icon: 'ph:brain-bold' },
  delete_user_memory: { label: '遗忘指定财务记忆', icon: 'ph:eraser-bold' },
  get_exchange_rate: { label: '查询外汇汇率', icon: 'ph:currency-circle-dollar-bold' },
  get_market_pulse: { label: '读取市场脉搏', icon: 'ph:newspaper-bold' },
  list_skills: { label: '列出可用技能', icon: 'ph:sparkle-bold' },
  use_skill: { label: '调用领域技能', icon: 'ph:magic-wand-bold' },
  web_search: { label: '全网实时检索', icon: 'ph:globe-bold' },
  fetch_webpage: { label: '读取网页正文', icon: 'ph:article-bold' },
  analyze_financial_health: { label: '财务健康度体检', icon: 'ph:heartbeat-bold' },
  calculate_compound_interest: { label: '计算复利回报', icon: 'ph:percent-bold' },
  calculate_loan_repayment: { label: '计算还款排期', icon: 'ph:calendar-check-bold' },
  get_current_time: { label: '获取当前时间', icon: 'ph:clock-bold' },
  calculate_date_range: { label: '核算时间周期', icon: 'ph:calendar-blank-bold' },
  execute_workflow_step: { label: '执行工作流步骤', icon: 'ph:git-merge-bold' },
  query_assets: { label: '查询持仓资产', icon: 'ph:vault-bold' },
  list_assets: { label: '获取资产列表', icon: 'ph:vault-bold' },
  sync_quotes: { label: '同步市场行情', icon: 'ph:trend-up-bold' },
  fetch_market_index: { label: '查询大盘指数', icon: 'ph:chart-line-bold' },
}

export function formatFallbackToolName(name: string): string {
  if (!name) return '未知工具'
  return name
    .replace(/[_-]+/g, ' ')
    .trim()
    .replace(/\b\w/g, (c) => c.toUpperCase())
}

export function getToolLabel(name: string): string {
  return TOOL_META_MAP[name]?.label || formatFallbackToolName(name)
}

export function getToolIcon(name: string): string {
  return TOOL_META_MAP[name]?.icon || 'ph:cube-bold'
}

export function getToolSemanticSummary(name: string, argsStr?: string): string {
  const baseLabel = getToolLabel(name)
  if (!argsStr || !argsStr.trim()) return baseLabel

  try {
    const parsed = JSON.parse(argsStr)
    if (typeof parsed !== 'object' || !parsed) return baseLabel

    if (name === 'web_search' && parsed.query) {
      return `搜索: "${parsed.query}"`
    }
    if (name === 'fetch_webpage' && parsed.url) {
      const shortUrl = String(parsed.url)
        .replace(/^https?:\/\//, '')
        .split('/')[0]
      return `读取网页: ${shortUrl}`
    }
    if (name === 'get_daily_expenses') {
      if (parsed.start_date && parsed.end_date) {
        return `检索流水: ${parsed.start_date} ~ ${parsed.end_date}`
      }
      if (parsed.start_date) {
        return `检索 ${parsed.start_date} 起流水`
      }
    }
    if (name === 'get_expense_by_category' && parsed.category_name) {
      return `分类统计: 【${parsed.category_name}】开销`
    }
    if (name === 'get_asset_detail' && (parsed.asset_name || parsed.asset_id)) {
      return `查询资产: ${parsed.asset_name || `ID #${parsed.asset_id}`}`
    }
    if (name === 'propose_daily_expense') {
      const amt = parsed.amount ? maskAmountText(`¥${parsed.amount}`) : ''
      const note = parsed.note || parsed.category_name || ''
      return `拟记账: ${amt} ${note}`.trim()
    }
    if (name === 'propose_transfer') {
      const amt = parsed.amount ? maskAmountText(`¥${parsed.amount}`) : ''
      return `拟调拨资金: ${amt}`.trim()
    }
    if (name === 'propose_create_category' && parsed.name) {
      return `拟建分类: ${parsed.name}`
    }
    if (name === 'propose_create_tag' && parsed.name) {
      return `拟建标签: ${parsed.name}`
    }
    if (name === 'propose_savings_goal' && parsed.name) {
      return `拟设目标: ${parsed.name}`
    }
    if (name === 'propose_transaction' && parsed.transaction_type) {
      const amt = parsed.amount ? maskAmountText(`¥${parsed.amount}`) : ''
      return `拟录交易(${parsed.transaction_type}): ${amt}`.trim()
    }
    if (name === 'get_budget_status' && parsed.month) {
      return `预算执行: ${parsed.month}`
    }
    if (name === 'get_exchange_rate' && (parsed.from_currency || parsed.to_currency)) {
      return `汇率换算: ${parsed.from_currency || ''} ➔ ${parsed.to_currency || 'CNY'}`
    }
    if (name === 'calculate_compound_interest' && parsed.principal) {
      return `复利测算: 本金 ${maskAmountText(`¥${parsed.principal}`)}`
    }
    if (name === 'calculate_loan_repayment' && parsed.principal) {
      return `还款测算: 贷款 ${maskAmountText(`¥${parsed.principal}`)}`
    }
    if (name === 'execute_workflow_step' && parsed.step_title) {
      return `步骤: ${parsed.step_title}`
    }
  } catch {
    // fallback to base label
  }

  return baseLabel
}

export function getResultSummary(resultStr?: string): string {
  if (!resultStr || !resultStr.trim()) return '完成'
  try {
    const res = JSON.parse(resultStr)
    if (Array.isArray(res)) {
      return `返回 ${res.length} 条数据`
    }
    if (res && typeof res === 'object') {
      if (Array.isArray(res.items)) return `返回 ${res.items.length} 条数据`
      if (Array.isArray(res.data)) return `返回 ${res.data.length} 条数据`
      if (res.total !== undefined) return `共 ${res.total} 笔`
      if (res.status === 'ok' || res.code === 0) return '执行成功'
    }
  } catch {
    if (resultStr.length < 24) return resultStr
  }
  return '完成'
}
