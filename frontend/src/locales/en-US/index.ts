import { enUSCore } from './core'
import { enUSFinance } from './finance'
import { enUSSettings } from './settings'
import { enUSErrors } from './errors'
import { enUSViewsCore } from './viewsCore'

export const enUS = {
  ...enUSCore,
  ...enUSFinance,
  ...enUSSettings,
  ...enUSErrors,
  ...enUSViewsCore,
}
