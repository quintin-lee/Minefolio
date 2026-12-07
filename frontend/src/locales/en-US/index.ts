import { enUSCore } from './core'
import { enUSFinance } from './finance'
import { enUSSettings } from './settings'
import { enUSErrors } from './errors'

export const enUS = {
  ...enUSCore,
  ...enUSFinance,
  ...enUSSettings,
  ...enUSErrors,
}
