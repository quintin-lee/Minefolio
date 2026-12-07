import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { describe, expect, it } from 'vitest'
import type {
  Account,
  AccountInput,
  AccountUpdate,
  Asset,
  AssetInput,
  CategoryInput,
  CategoryType,
  DailyExpenseInput,
  Direction,
  ExpenseType,
  Transaction,
  TransactionInput,
  TransactionType,
} from '@/types/core'
import type {
  HoldingsReport,
  PortfolioAnalyticsReport,
  PortfolioRebalanceReport,
  RebalanceDimension,
  SaveTargetAllocationsResp,
  TargetAllocationInput,
} from '@/api/reports'
import type { ApiEnvelope } from '@/utils/http'
import type {
  OaAccount,
  OaAccountInput,
  OaAccountUpdate,
  OaAsset,
  OaAssetInput,
  OaCategoryInput,
  OaCategoryType,
  OaDailyExpenseInput,
  OaDirection,
  OaErrorEnvelope,
  OaExpenseType,
  OaHoldingsReport,
  OaPortfolioAnalyticsReport,
  OaPortfolioRebalanceReport,
  OaRebalanceDimension,
  OaSaveTargetAllocationsResp,
  OaTargetAllocationInput,
  OaTransaction,
  OaTransactionInput,
  OaTransactionType,
  OpenApiPaths,
} from '@/types/openapi.generated'

// Compile-time structural parity checks between frontend domain types and OpenAPI 3.1 schemas.
type AssertMutual<A, B extends A> = A extends B ? true : never
type AssertHasMethod<P extends keyof OpenApiPaths, M extends OpenApiPaths[P]> = M

const _txTypeParity: [
  AssertMutual<TransactionType, OaTransactionType>,
  AssertMutual<CategoryType, OaCategoryType>,
  AssertMutual<ExpenseType, OaExpenseType>,
  AssertMutual<Direction, OaDirection>,
  AssertMutual<RebalanceDimension, OaRebalanceDimension>,
] = [true, true, true, true, true]

const _domainModelParity: [
  AssertMutual<CategoryInput, OaCategoryInput>,
  AssertMutual<AccountInput, OaAccountInput>,
  AssertMutual<AccountUpdate, OaAccountUpdate>,
  AssertMutual<Account, OaAccount>,
  AssertMutual<AssetInput, OaAssetInput>,
  AssertMutual<Asset, OaAsset>,
  AssertMutual<TransactionInput, OaTransactionInput>,
  AssertMutual<Transaction, OaTransaction>,
  AssertMutual<DailyExpenseInput, OaDailyExpenseInput>,
  AssertMutual<HoldingsReport, OaHoldingsReport>,
  AssertMutual<PortfolioAnalyticsReport, OaPortfolioAnalyticsReport>,
  AssertMutual<PortfolioRebalanceReport, OaPortfolioRebalanceReport>,
  AssertMutual<TargetAllocationInput, OaTargetAllocationInput>,
  AssertMutual<SaveTargetAllocationsResp, OaSaveTargetAllocationsResp>,
] = [true, true, true, true, true, true, true, true, true, true, true, true, true, true]

// Ensure ApiEnvelope error shape satisfies OaErrorEnvelope and core routes exist with expected methods.
type EnvelopeToError = Pick<ApiEnvelope, 'code' | 'error_key' | 'message'>
const _errEnvelopeParity: AssertMutual<OaErrorEnvelope, EnvelopeToError & { data?: null }> = true

const _coreEndpoints: [
  AssertHasMethod<'/api/auth/login', 'POST'>,
  AssertHasMethod<'/api/auth/me', 'GET'>,
  AssertHasMethod<'/api/accounts', 'GET' | 'POST'>,
  AssertHasMethod<'/api/assets', 'GET' | 'POST'>,
  AssertHasMethod<'/api/transactions', 'GET' | 'POST'>,
  AssertHasMethod<'/api/transfers', 'POST'>,
  AssertHasMethod<'/api/daily-expenses', 'GET' | 'POST'>,
  AssertHasMethod<'/api/reports/holdings', 'GET'>,
  AssertHasMethod<'/api/reports/portfolio/analytics', 'GET'>,
  AssertHasMethod<'/api/reports/portfolio/rebalance', 'GET'>,
  AssertHasMethod<'/api/reports/portfolio/target-allocations', 'PUT'>,
  AssertHasMethod<'/api/market/indices', 'GET'>,
  AssertHasMethod<'/api/dca/plans', 'GET' | 'POST'>,
  AssertHasMethod<'/api/cashflow/calendar', 'GET'>,
  AssertHasMethod<'/api/notifications', 'GET'>,
] = [
  'POST',
  'GET',
  'GET',
  'POST',
  'POST',
  'POST',
  'POST',
  'GET',
  'GET',
  'GET',
  'PUT',
  'GET',
  'GET',
  'GET',
  'GET',
]

describe('OpenAPI 3.1 contract baseline', () => {
  const rootDir = resolve(process.cwd(), '..')
  const specText = readFileSync(resolve(rootDir, 'docs/openapi/openapi.yaml'), 'utf8')
  const generatedText = readFileSync(
    resolve(process.cwd(), 'src/types/openapi.generated.ts'),
    'utf8',
  )

  it('keeps compile-time parity witnesses intact', () => {
    expect(_txTypeParity.every(Boolean)).toBe(true)
    expect(_domainModelParity.every(Boolean)).toBe(true)
    expect(_errEnvelopeParity).toBe(true)
    expect(_coreEndpoints.length).toBe(15)
  })

  it('defines OpenAPI 3.1.0 envelope, auth security schemes, and ledger/idempotency headers', () => {
    expect(specText).toContain('openapi: 3.1.0')
    expect(specText).toContain('BearerAuth:')
    expect(specText).toContain('GatewayToken:')
    expect(specText).toContain('ErrorEnvelope:')
    expect(specText).toContain('error_key:')
    expect(specText).toContain('X-Ledger-Id')
    expect(specText).toContain('Idempotency-Key')
  })

  it('includes corporate action enums and portfolio analytics/rebalance endpoints in generated types', () => {
    for (const action of ['split', 'reverse_split', 'stock_dividend', 'drip']) {
      expect(generatedText).toContain(`'${action}'`)
    }
    for (const endpoint of [
      '/api/reports/portfolio/analytics',
      '/api/reports/portfolio/rebalance',
      '/api/reports/portfolio/target-allocations',
      '/api/market/indices',
      '/api/transactions',
      '/api/daily-expenses',
    ]) {
      expect(generatedText).toContain(`'${endpoint}':`)
    }
  })
})
