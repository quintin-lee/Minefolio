import { enUSCore } from './core'
import { enUSFinance } from './finance'
import { enUSSettings } from './settings'
import { enUSSettingsAi } from './settingsAi'
import { enUSErrors } from './errors'
import { enUSViewsCore } from './viewsCore'
import { enUSViewsPortfolio } from './viewsPortfolio'
import { enUSViewsAi } from './viewsAi'
import { enUSViewsMobileCore } from './viewsMobileCore'
import { enUSViewsMobileFinance } from './viewsMobileFinance'
import { enUSRecurring } from './recurring'

export const enUS = {
  ...enUSCore,
  ...enUSFinance,
  ...enUSSettings,
  ...enUSSettingsAi,
  ...enUSErrors,
  ...enUSViewsCore,
  ...enUSViewsPortfolio,
  ...enUSViewsAi,
  ...enUSViewsMobileCore,
  ...enUSViewsMobileFinance,
  ...enUSRecurring,
}
