import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { describe, expect, it } from 'vitest'
import type {
  Account,
  AccountInput,
  AccountUpdate,
  Asset,
  AssetInput,
  Category,
  CategoryInput,
  CategoryType,
  DailyExpenseInput,
  Direction,
  ExpenseMonthly,
  ExpenseType,
  Summary,
  Tag,
  Transaction,
  TransactionInput,
  TransactionMonthly,
  TransactionType,
} from '@/types/core'
import type {
  CashflowCalendarEvent,
  CashflowSchedule,
  DcaExecution,
  DcaPlan,
  DcaPlanSummary,
  MonthlyCashflowSummary,
} from '@/types/planning'
import type { AiSession } from '@/api/ai'
import type {
  AccountReconcileCommitResult,
  AccountReconcilePreviewResult,
  ReconcileAssetItem,
} from '@/api/accounts'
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
  OaAccountReconcileCommitResult,
  OaAccountReconcilePreviewResult,
  OaAccountUpdate,
  OaAiSession,
  OaAsset,
  OaAssetInput,
  OaCashflowCalendarEvent,
  OaCashflowSchedule,
  OaCategory,
  OaCategoryInput,
  OaCategoryType,
  OaDailyExpenseInput,
  OaDcaExecution,
  OaDcaPlan,
  OaDcaPlanSummary,
  OaDirection,
  OaErrorEnvelope,
  OaExpenseMonthly,
  OaExpenseType,
  OaHoldingsReport,
  OaMonthlyCashflowSummary,
  OaPortfolioAnalyticsReport,
  OaPortfolioRebalanceReport,
  OaRebalanceDimension,
  OaReconcileAssetItem,
  OaSaveTargetAllocationsResp,
  OaSummaryReport,
  OaTag,
  OaTargetAllocationInput,
  OaTransaction,
  OaTransactionInput,
  OaTransactionMonthly,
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
  AssertMutual<Category, OaCategory>,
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
  AssertMutual<Tag, OaTag>,
  AssertMutual<ReconcileAssetItem, OaReconcileAssetItem>,
  AssertMutual<AccountReconcilePreviewResult, OaAccountReconcilePreviewResult>,
  AssertMutual<AccountReconcileCommitResult, OaAccountReconcileCommitResult>,
  AssertMutual<Summary, OaSummaryReport>,
  AssertMutual<ExpenseMonthly, OaExpenseMonthly>,
  AssertMutual<TransactionMonthly, OaTransactionMonthly>,
  AssertMutual<DcaPlan, OaDcaPlan>,
  AssertMutual<DcaPlanSummary, OaDcaPlanSummary>,
  AssertMutual<DcaExecution, OaDcaExecution>,
  AssertMutual<CashflowSchedule, OaCashflowSchedule>,
  AssertMutual<CashflowCalendarEvent, OaCashflowCalendarEvent>,
  AssertMutual<MonthlyCashflowSummary, OaMonthlyCashflowSummary>,
  AssertMutual<AiSession, OaAiSession>,
] = [
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
  true,
]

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
  AssertHasMethod<'/api/dca/plans/summary', 'GET'>,
  AssertHasMethod<'/api/dca/executions/pending', 'GET'>,
  AssertHasMethod<'/api/cashflow/schedules', 'GET' | 'POST'>,
  AssertHasMethod<'/api/cashflow/calendar', 'GET'>,
  AssertHasMethod<'/api/cashflow/confirm', 'POST'>,
  AssertHasMethod<'/api/daily-expenses/monthly', 'GET'>,
  AssertHasMethod<'/api/transactions/monthly', 'GET'>,
  AssertHasMethod<'/api/summary', 'GET'>,
  AssertHasMethod<'/api/ai/sessions', 'GET' | 'POST'>,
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
  'GET',
  'GET',
  'POST',
  'GET',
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
    expect(_coreEndpoints.length).toBe(23)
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
      '/api/transactions/monthly',
      '/api/daily-expenses',
      '/api/daily-expenses/monthly',
      '/api/summary',
      '/api/dca/plans',
      '/api/dca/plans/summary',
      '/api/cashflow/schedules',
      '/api/cashflow/calendar',
      '/api/ai/sessions',
      '/api/accounts',
      '/api/assets',
      '/api/categories',
      '/api/tags',
      '/api/transfers',
    ]) {
      expect(generatedText).toContain(`'${endpoint}':`)
    }
    expect(generatedText).toContain('OaTag')
    expect(generatedText).toContain('OaAccountReconcileCommitResult')
    expect(generatedText).toContain('OaExpenseMonthly')
    expect(generatedText).toContain('OaMonthlyCashflowSummary')
  })
})
