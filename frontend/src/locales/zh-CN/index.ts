import { zhCNCore } from './core'
import { zhCNFinance } from './finance'
import { zhCNSettings } from './settings'
import { zhCNErrors } from './errors'
import { zhCNViewsCore } from './viewsCore'
import { zhCNViewsPortfolio } from './viewsPortfolio'
import { zhCNViewsAi } from './viewsAi'

export const zhCN = {
  ...zhCNCore,
  ...zhCNFinance,
  ...zhCNSettings,
  ...zhCNErrors,
  ...zhCNViewsCore,
  ...zhCNViewsPortfolio,
  ...zhCNViewsAi,
}
