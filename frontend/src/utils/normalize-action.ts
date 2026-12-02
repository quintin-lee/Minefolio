import type { ProposedAction } from '@/components/ActionCard.vue'

export type ActionType =
  | 'daily_expense'
  | 'transfer'
  | 'create_category'
  | 'create_tag'
  | 'savings_goal'
  | 'transaction'
  | 'update_daily_expense'
  | 'delete_daily_expense'
  | 'update_transaction'
  | 'delete_transaction'
  | 'create_asset'
  | 'update_asset'
  | 'delete_asset'
  | 'set_budget'
  | 'delete_budget'
  | 'delete_savings_goal'
  | 'create_dca_plan'
  | 'update_dca_plan'
  | 'toggle_dca_plan'
  | 'delete_dca_plan'
  | 'execute_l3_skill'

export const SUPPORTED_ACTION_TYPES: readonly ActionType[] = [
  'daily_expense',
  'transfer',
  'create_category',
  'create_tag',
  'savings_goal',
  'transaction',
  'update_daily_expense',
  'delete_daily_expense',
  'update_transaction',
  'delete_transaction',
  'create_asset',
  'update_asset',
  'delete_asset',
  'set_budget',
  'delete_budget',
  'delete_savings_goal',
  'create_dca_plan',
  'update_dca_plan',
  'toggle_dca_plan',
  'delete_dca_plan',
  'execute_l3_skill',
] as const

export const PROPOSE_TOOL_ACTION_MAP: Record<string, ActionType> = {
  propose_daily_expense: 'daily_expense',
  propose_transfer: 'transfer',
  propose_create_category: 'create_category',
  propose_create_tag: 'create_tag',
  propose_savings_goal: 'savings_goal',
  propose_transaction: 'transaction',
  propose_update_daily_expense: 'update_daily_expense',
  propose_delete_daily_expense: 'delete_daily_expense',
  propose_update_transaction: 'update_transaction',
  propose_delete_transaction: 'delete_transaction',
  propose_create_asset: 'create_asset',
  propose_update_asset: 'update_asset',
  propose_delete_asset: 'delete_asset',
  propose_set_budget: 'set_budget',
  propose_delete_budget: 'delete_budget',
  propose_delete_savings_goal: 'delete_savings_goal',
  propose_create_dca_plan: 'create_dca_plan',
  propose_update_dca_plan: 'update_dca_plan',
  propose_toggle_dca_plan: 'toggle_dca_plan',
  propose_delete_dca_plan: 'delete_dca_plan',
  use_skill: 'execute_l3_skill',
}

export interface ActionUiMeta {
  title: string
  icon: string
  confirmLabel: string
  successBanner: string
  danger?: boolean
}

export const ACTION_UI_META: Record<ActionType, ActionUiMeta> = {
  daily_expense: {
    title: '拟记日常支出',
    icon: 'ph:shopping-bag-bold',
    confirmLabel: '确认记账入库',
    successBanner: '已成功写入账单，关联资产账户余额已实时联动更新！',
  },
  transfer: {
    title: '拟记账户转账',
    icon: 'ph:arrows-left-right-bold',
    confirmLabel: '确认记账入库',
    successBanner: '已成功写入转账，关联资产账户余额已实时联动更新！',
  },
  create_category: {
    title: '拟新建分类',
    icon: 'ph:folder-plus-bold',
    confirmLabel: '确认创建分类',
    successBanner: '分类已创建并生效！',
  },
  create_tag: {
    title: '拟新建标签',
    icon: 'ph:tag-bold',
    confirmLabel: '确认创建标签',
    successBanner: '标签已创建并生效！',
  },
  savings_goal: {
    title: '拟保存储蓄目标',
    icon: 'ph:target-bold',
    confirmLabel: '确认保存目标',
    successBanner: '储蓄目标已保存！',
  },
  transaction: {
    title: '拟录入资产交易',
    icon: 'ph:chart-line-up-bold',
    confirmLabel: '确认提交交易',
    successBanner: '交易已入库，资产持仓与余额已同步更新！',
  },
  update_daily_expense: {
    title: '拟修改日常收支',
    icon: 'ph:pencil-line-bold',
    confirmLabel: '确认修改流水',
    successBanner: '日常收支已更新，关联账户余额已同步重算！',
  },
  delete_daily_expense: {
    title: '高危：拟删除日常收支',
    icon: 'ph:trash-bold',
    confirmLabel: '确认删除并回滚余额',
    successBanner: '日常收支已删除，关联账户余额已回滚！',
    danger: true,
  },
  update_transaction: {
    title: '拟修改资产交易',
    icon: 'ph:pencil-line-bold',
    confirmLabel: '确认修改交易',
    successBanner: '交易已更新，持仓与关联资金余额已重新回放！',
  },
  delete_transaction: {
    title: '高危：拟删除资产交易',
    icon: 'ph:trash-bold',
    confirmLabel: '确认删除交易并回滚',
    successBanner: '交易已删除，持仓、关联转账/手续费与余额已回滚！',
    danger: true,
  },
  create_asset: {
    title: '拟新增资产账户',
    icon: 'ph:vault-bold',
    confirmLabel: '确认创建资产',
    successBanner: '资产账户已创建！',
  },
  update_asset: {
    title: '拟修改资产账户',
    icon: 'ph:pencil-line-bold',
    confirmLabel: '确认更新资产',
    successBanner: '资产属性与持仓估值已更新！',
  },
  delete_asset: {
    title: '高危：拟删除资产账户',
    icon: 'ph:warning-octagon-bold',
    confirmLabel: '确认永久删除资产',
    successBanner: '资产账户已删除！',
    danger: true,
  },
  set_budget: {
    title: '拟设置月度预算',
    icon: 'ph:gauge-bold',
    confirmLabel: '确认保存预算',
    successBanner: '月度预算上限已保存，预算预警将立即生效！',
  },
  delete_budget: {
    title: '高危：拟删除月度预算',
    icon: 'ph:trash-bold',
    confirmLabel: '确认删除预算上限',
    successBanner: '预算配置已删除！',
    danger: true,
  },
  delete_savings_goal: {
    title: '高危：拟删除储蓄目标',
    icon: 'ph:trash-bold',
    confirmLabel: '确认删除目标',
    successBanner: '储蓄目标已删除！',
    danger: true,
  },
  create_dca_plan: {
    title: '拟新建定投计划',
    icon: 'ph:calendar-plus-bold',
    confirmLabel: '确认创建定投',
    successBanner: '定投计划已创建！',
  },
  update_dca_plan: {
    title: '拟修改定投计划',
    icon: 'ph:pencil-line-bold',
    confirmLabel: '确认更新定投',
    successBanner: '定投计划已更新！',
  },
  toggle_dca_plan: {
    title: '拟变更定投状态',
    icon: 'ph:arrows-clockwise-bold',
    confirmLabel: '确认变更状态',
    successBanner: '定投计划状态已更新！',
  },
  delete_dca_plan: {
    title: '高危：拟删除定投计划',
    icon: 'ph:trash-bold',
    confirmLabel: '确认删除定投计划',
    successBanner: '定投计划已删除！',
    danger: true,
  },
  execute_l3_skill: {
    title: '高危：拟执行 L3 技能脚本',
    icon: 'ph:terminal-window-bold',
    confirmLabel: '确认沙箱执行',
    successBanner: 'L3 技能脚本已在受限沙箱执行完成！',
    danger: true,
  },
}

export function isSupportedActionType(val: unknown): val is ActionType {
  return typeof val === 'string' && (SUPPORTED_ACTION_TYPES as readonly string[]).includes(val)
}

/**
 * 将 LLM 输出的扁平 action 卡片 JSON 归一化为 ActionCard 期望的嵌套结构。
 */
export function normalizeActionCard(raw: Record<string, unknown>): ProposedAction {
  const actionType = isSupportedActionType(raw.action_type) ? raw.action_type : null

  if (!actionType) {
    return raw as unknown as ProposedAction
  }

  if (raw.data && typeof raw.data === 'object') {
    return raw as unknown as ProposedAction
  }

  const data: Record<string, unknown> = {}
  const rest: Record<string, unknown> = {}
  for (const [k, v] of Object.entries(raw)) {
    if (k === 'action_type' || k === 'status') {
      rest[k] = v
    } else {
      data[k] = v
    }
  }
  rest.data = data
  return rest as unknown as ProposedAction
}
