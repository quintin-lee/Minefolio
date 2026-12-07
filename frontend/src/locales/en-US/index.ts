import { enUSCore } from './core'
import { enUSFinance } from './finance'
import { enUSSettings } from './settings'
import { enUSErrors } from './errors'
import { enUSViewsCore } from './viewsCore'
import { enUSViewsPortfolio } from './viewsPortfolio'
import { enUSViewsAi } from './viewsAi'

export const enUS = {
  ...enUSCore,
  ...enUSFinance,
  ...enUSSettings,
  ...enUSErrors,
  ...enUSViewsCore,
  ...enUSViewsPortfolio,
  ...enUSViewsAi,
}
