export type DataDomain =
  | 'expenses'
  | 'transactions'
  | 'assets'
  | 'accounts'
  | 'plans'
  | 'categories'
  | 'tags'
  | 'reports'
  | 'ai_memory'

export type DataUpdateSource = 'copilot' | 'quick-record' | 'system'

export interface DataUpdatedDetail {
  domains: DataDomain[]
  source: DataUpdateSource
}

export const DATA_UPDATED_EVENT = 'minefolio:data-updated'

const ACTION_DOMAIN_MAP: Record<string, DataDomain[]> = {
  daily_expense: ['expenses', 'assets', 'reports'],
  update_daily_expense: ['expenses', 'assets', 'reports'],
  delete_daily_expense: ['expenses', 'assets', 'reports'],
  transfer: ['transactions', 'assets', 'reports'],
  transaction: ['transactions', 'assets', 'reports'],
  update_transaction: ['transactions', 'assets', 'reports'],
  delete_transaction: ['transactions', 'assets', 'reports'],
  create_asset: ['assets', 'accounts', 'reports'],
  update_asset: ['assets', 'accounts', 'reports'],
  delete_asset: ['assets', 'accounts', 'reports'],
  set_budget: ['expenses', 'reports'],
  delete_budget: ['expenses', 'reports'],
  savings_goal: ['plans'],
  delete_savings_goal: ['plans'],
  create_dca_plan: ['plans'],
  update_dca_plan: ['plans'],
  toggle_dca_plan: ['plans'],
  delete_dca_plan: ['plans'],
  create_category: ['categories'],
  create_tag: ['tags'],
}

export function mapActionTypeToDomains(actionType: string): DataDomain[] {
  return [...(ACTION_DOMAIN_MAP[actionType] ?? ['assets', 'reports'])]
}

export function mergeActionDomains(actionTypes: string[]): DataDomain[] {
  const set = new Set<DataDomain>()
  for (const t of actionTypes) {
    for (const d of mapActionTypeToDomains(t)) {
      set.add(d)
    }
  }
  return Array.from(set)
}

export function emitDataUpdated(domains: DataDomain[], source: DataUpdateSource = 'system'): void {
  if (typeof window === 'undefined' || domains.length === 0) return
  const unique = Array.from(new Set(domains))
  window.dispatchEvent(
    new CustomEvent<DataUpdatedDetail>(DATA_UPDATED_EVENT, {
      detail: { domains: unique, source },
    }),
  )
}
