import { zhCNCore } from './core'
import { zhCNFinance } from './finance'
import { zhCNSettings } from './settings'
import { zhCNSettingsAi } from './settingsAi'
import { zhCNErrors } from './errors'
import { zhCNViewsCore } from './viewsCore'
import { zhCNViewsPortfolio } from './viewsPortfolio'
import { zhCNViewsAi } from './viewsAi'
import { zhCNViewsMobileCore } from './viewsMobileCore'
import { zhCNViewsMobileFinance } from './viewsMobileFinance'
import { zhCNRecurring } from './recurring'

export const zhCN = {
  ...zhCNCore,
  ...zhCNFinance,
  ...zhCNSettings,
  ...zhCNSettingsAi,
  ...zhCNErrors,
  ...zhCNViewsCore,
  ...zhCNViewsPortfolio,
  ...zhCNViewsAi,
  ...zhCNViewsMobileCore,
  ...zhCNViewsMobileFinance,
  ...zhCNRecurring,
}
