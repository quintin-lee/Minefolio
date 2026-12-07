import { zhCNCore } from './core'
import { zhCNFinance } from './finance'
import { zhCNSettings } from './settings'
import { zhCNErrors } from './errors'
import { zhCNViewsCore } from './viewsCore'

export const zhCN = {
  ...zhCNCore,
  ...zhCNFinance,
  ...zhCNSettings,
  ...zhCNErrors,
  ...zhCNViewsCore,
}
