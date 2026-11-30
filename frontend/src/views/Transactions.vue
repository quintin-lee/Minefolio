<template>
  <div class="transactions-page">
    <PageHeader :title="t('nav.transactions')">
      <template #actions>
        <el-button type="primary" class="action-btn" @click="openDialog()">
          <el-icon><Plus /></el-icon> 新增交易
        </el-button>
        <el-tooltip content="导出 CSV" placement="bottom">
          <el-button :icon="Download" circle class="action-icon-btn" @click="exportCsv" />
        </el-tooltip>
        <el-tooltip content="导入 CSV" placement="bottom">
          <el-button
            :icon="Upload"
            circle
            class="action-icon-btn"
            @click="importDialogVisible = true"
          />
        </el-tooltip>
      </template>
    </PageHeader>

    <!-- 顶部汇总统计卡片 -->
    <el-row :gutter="16" class="summary-cards">
      <el-col :xs="24" :sm="12" :lg="6">
        <div
          class="summary-card-with-bar"
          :class="monthlyTotalVolume > 0 ? 'bar-cyan' : 'bar-neutral'"
        >
          <SummaryCard
            label="本月交易总额"
            :value="formatCurrency(monthlyTotalVolume)"
            :type="monthlyTotalVolume > 0 ? 'highlight' : 'neutral'"
            extra-class="font-mono"
          />
        </div>
      </el-col>
      <el-col :xs="24" :sm="12" :lg="6">
        <div
          class="summary-card-with-bar"
          :class="monthlyInflows > 0 ? 'bar-income' : 'bar-neutral'"
        >
          <SummaryCard
            label="卖出/存入/收益"
            :value="monthlyInflows > 0 ? '+' + formatCurrency(monthlyInflows) : formatCurrency(0)"
            :type="monthlyInflows > 0 ? 'income' : 'neutral'"
            extra-class="font-mono"
          />
        </div>
      </el-col>
      <el-col :xs="24" :sm="12" :lg="6">
        <div
          class="summary-card-with-bar"
          :class="monthlyOutflows > 0 ? 'bar-expense' : 'bar-neutral'"
        >
          <SummaryCard
            label="买入/取出/支出"
            :value="monthlyOutflows > 0 ? '-' + formatCurrency(monthlyOutflows) : formatCurrency(0)"
            :type="monthlyOutflows > 0 ? 'expense' : 'neutral'"
            extra-class="font-mono"
          />
        </div>
      </el-col>
      <el-col :xs="24" :sm="12" :lg="6">
        <div class="summary-card-with-bar" :class="monthlyCount > 0 ? 'bar-amber' : 'bar-neutral'">
          <SummaryCard
            label="本月交易笔数"
            :value="monthlyCount + ' 笔'"
            :type="monthlyCount > 0 ? 'highlight' : 'neutral'"
            extra-class="font-mono"
            :maskable="false"
          />
        </div>
      </el-col>
    </el-row>

    <!-- 筛选与表格主面板 -->
    <div class="main-panel">
      <div class="filter-panel">
        <el-form :inline="true" :model="filters" class="premium-filters">
          <el-form-item label="资产账户">
            <el-select
              v-model="filters.asset_id"
              placeholder="全部资产"
              clearable
              class="filter-select"
            >
              <el-option
                v-for="a in assets"
                :key="a.id"
                :label="assetLabel(a)"
                :value="String(a.id)"
              />
            </el-select>
          </el-form-item>
          <el-form-item label="交易分类">
            <el-cascader
              v-model="filters.category_id"
              :options="categoryTree as any"
              :props="{
                checkStrictly: true,
                value: 'id',
                label: 'name',
                emitPath: false,
                children: 'children',
              }"
              placeholder="全部分类"
              clearable
              class="filter-select"
            />
          </el-form-item>
          <el-form-item label="交易类型">
            <el-select
              v-model="filters.type"
              placeholder="全部类型"
              clearable
              class="filter-select"
            >
              <el-option
                v-for="tt in transactionTypes"
                :key="tt.value"
                :label="tt.label"
                :value="tt.value"
              />
            </el-select>
          </el-form-item>
          <el-form-item label="日期范围">
            <el-date-picker
              v-model="filters.dateRange"
              type="daterange"
              start-placeholder="开始日期"
              end-placeholder="结束日期"
              value-format="YYYY-MM-DD"
              class="filter-date"
            />
          </el-form-item>
          <el-form-item class="filter-actions">
            <el-button type="primary" class="search-btn" @click="handleSearch">查询</el-button>
            <el-button class="reset-btn" @click="resetFilters">重置</el-button>
          </el-form-item>
        </el-form>
      </div>

      <!-- 表格记录视图 -->
      <div class="table-container">
        <div class="table-scroll-x">
          <el-table
            ref="tableRef"
            v-loading="loading"
            :data="transactions"
            class="premium-table stream-table"
            row-class-name="premium-row"
            header-cell-class-name="premium-header"
            @selection-change="handleSelectionChange"
          >
            <el-table-column type="selection" width="42" align="center" />
            <el-table-column prop="transaction_date" label="日期" width="104" />
            <el-table-column
              prop="asset_name"
              label="账户资产"
              min-width="124"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <div class="asset-cell-stack">
                  <span class="asset-main-name">{{ row.asset_name }}</span>
                  <span v-if="isCompactTable && row.linked_asset_name" class="linked-sub-hint">
                    关联: {{ row.linked_asset_name }}
                  </span>
                </div>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isCompactTable"
              prop="linked_asset_name"
              label="扣款/回流账户"
              min-width="116"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <el-tag
                  v-if="row.linked_asset_name"
                  size="small"
                  type="warning"
                  effect="light"
                  class="type-badge"
                  round
                >
                  {{ row.linked_asset_name }}
                </el-tag>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column prop="transaction_type" label="交易类型" width="88">
              <template #default="{ row }">
                <el-tag
                  :type="typeTag(row.transaction_type)"
                  effect="light"
                  class="type-badge"
                  round
                >
                  {{ typeLabel(row.transaction_type) }}
                </el-tag>
              </template>
            </el-table-column>
            <el-table-column
              prop="category_name"
              label="交易分类"
              min-width="96"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <span v-if="row.category_name" class="category-pill">{{ row.category_name }}</span>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column prop="amount" label="交易金额" width="134" align="right">
              <template #default="{ row }">
                <div class="amount-cell-stack">
                  <span
                    :class="[
                      'mono-amount',
                      isIncomeType(row.transaction_type) ? 'income-text' : 'expense-text',
                    ]"
                  >
                    {{ isIncomeType(row.transaction_type) ? '+' : '-'
                    }}{{ formatCurrency(row.amount, row.currency) }}
                  </span>
                  <span
                    v-if="isNarrowTable && (row.quantity > 0 || row.price_per_unit > 0)"
                    class="trade-sub-hint mf-amount-mask font-mono"
                  >
                    {{ formatCurrency(row.price_per_unit || 0, row.currency) }} ×
                    {{ row.quantity || 0 }}
                  </span>
                </div>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isNarrowTable"
              label="单价 × 数量"
              min-width="132"
              align="center"
            >
              <template #default="{ row }">
                <div
                  v-if="row.quantity > 0 || row.price_per_unit > 0"
                  class="trade-detail mf-amount-mask font-mono"
                >
                  <span class="price-tag">{{
                    formatCurrency(row.price_per_unit || 0, row.currency)
                  }}</span>
                  <span class="times">×</span>
                  <span class="qty-tag">{{ row.quantity || 0 }}</span>
                </div>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column
              v-if="showFeeCol && !isCompactTable"
              label="手续费"
              width="88"
              align="right"
            >
              <template #default="{ row }">
                <span v-if="row.fee && row.fee > 0" class="mono-amount expense-text">{{
                  formatCurrency(row.fee, row.currency)
                }}</span>
                <span v-else class="muted-text">—</span>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isCompactTable"
              prop="currency"
              label="币种"
              width="72"
              align="center"
            >
              <template #default="{ row }">
                <el-tag size="small" type="info" effect="plain">{{ row.currency || 'CNY' }}</el-tag>
              </template>
            </el-table-column>
            <el-table-column
              v-if="!isCompactTable"
              prop="note"
              label="备注"
              min-width="130"
              show-overflow-tooltip
            >
              <template #default="{ row }">
                <span>{{ row.note || '-' }}</span>
              </template>
            </el-table-column>
            <el-table-column label="操作" width="88" align="center" fixed="right">
              <template #default="{ row }">
                <div class="action-buttons">
                  <el-tooltip content="编辑" placement="top">
                    <el-button
                      link
                      type="primary"
                      size="small"
                      :icon="Edit"
                      @click="openDialog(row)"
                    />
                  </el-tooltip>
                  <el-tooltip content="删除" placement="top">
                    <el-button
                      link
                      type="danger"
                      size="small"
                      :icon="Delete"
                      @click="handleDelete(row)"
                    />
                  </el-tooltip>
                </div>
              </template>
            </el-table-column>
            <template #empty>
              <el-empty description="暂无交易记录">
                <el-button type="primary" :icon="Plus" @click="openDialog()">记一笔交易</el-button>
              </el-empty>
            </template>
          </el-table>
        </div>
        <div v-if="total > 0" class="pagination-bar">
          <el-pagination
            v-model:current-page="page"
            v-model:page-size="pageSize"
            :total="total"
            :page-sizes="[10, 20, 50, 100]"
            layout="total, sizes, prev, pager, next, jumper"
            background
            @current-change="loadData"
            @size-change="handleSizeChange"
          />
        </div>
      </div>
    </div>

    <!-- 批量操作悬浮条 -->
    <transition name="slide-up">
      <div v-if="selectedTransactions.length > 0" class="floating-batch-bar">
        <div class="batch-bar-left">
          <span class="selected-badge">{{ selectedTransactions.length }}</span>
          <span>项已选中</span>
        </div>
        <div class="batch-bar-actions">
          <el-button
            size="small"
            type="danger"
            :loading="isBatchDeleting"
            @click="handleBatchDelete"
          >
            <el-icon><Delete /></el-icon> 批量删除
          </el-button>
          <el-button size="small" @click="handleBatchExport">
            <el-icon><Download /></el-icon> 导出所选
          </el-button>
          <el-button size="small" link @click="clearSelection">取消选择</el-button>
        </div>
      </div>
    </transition>

    <!-- 对话框：新增/编辑交易 -->
    <el-dialog
      v-model="dialogVisible"
      :title="editingId ? '编辑交易记录' : '新增交易记录'"
      width="540px"
      class="premium-dialog"
      destroy-on-close
    >
      <el-form
        ref="formRef"
        :model="form"
        :rules="rules"
        label-width="90px"
        class="premium-form"
        label-position="top"
      >
        <!-- 步骤指示器（仅新增模式） -->
        <el-steps
          v-if="!editingId"
          :active="step"
          finish-status="success"
          align-center
          style="margin-bottom: 24px"
        >
          <el-step title="基础信息" description="选择类型并填写核心字段" />
          <el-step title="完整信息" description="选择账户、分类和日期" />
        </el-steps>

        <!-- Step 1: 交易类型 + 核心字段（编辑模式同样展示） -->
        <template v-if="step === 0 || editingId">
          <el-row :gutter="16">
            <el-col :span="24">
              <el-form-item label="交易类型" prop="transaction_type">
                <el-select
                  v-model="form.transaction_type"
                  style="width: 100%"
                  @change="onTransactionTypeChange"
                >
                  <el-option
                    v-for="tt in transactionTypes"
                    :key="tt.value"
                    :label="tt.label"
                    :value="tt.value"
                  />
                </el-select>
              </el-form-item>
            </el-col>
          </el-row>

          <!-- 买入/卖出：单价 × 数量 + 手续费 -->
          <el-row v-if="isTradingType(form.transaction_type)" :gutter="16" class="trading-fields">
            <el-col :xs="24" :sm="8">
              <el-form-item :label="`交易单价 (${quantityUnit ? '元/' + quantityUnit : '单价'})`">
                <el-input-number
                  v-model="form.price_per_unit"
                  :precision="4"
                  :min="0"
                  style="width: 100%"
                  :controls="false"
                  placeholder="0.0000"
                  @input="calculateAmount"
                  @change="calculateAmount"
                />
              </el-form-item>
            </el-col>
            <el-col :xs="24" :sm="8">
              <el-form-item label="交易数量">
                <el-input-number
                  v-model="form.quantity"
                  :precision="4"
                  :min="0"
                  style="width: 100%"
                  :controls="false"
                  placeholder="0.0000"
                  @input="calculateAmount"
                  @change="calculateAmount"
                />
              </el-form-item>
            </el-col>
            <el-col :xs="24" :sm="8">
              <el-form-item label="手续费">
                <el-input-number
                  v-model="form.fee"
                  :precision="2"
                  :min="0"
                  style="width: 100%"
                  :controls="false"
                  placeholder="0.00"
                />
              </el-form-item>
            </el-col>
            <el-col v-if="form.amount > 0" :span="24">
              <div
                style="
                  font-size: 12px;
                  color: var(--el-text-color-secondary);
                  margin-top: -6px;
                  margin-bottom: 10px;
                "
              >
                预计成交总额：{{ formatCurrency(form.amount, form.currency) }}
              </div>
            </el-col>
          </el-row>

          <!-- 非交易类型：金额 -->
          <el-row v-else :gutter="16">
            <el-col :span="24">
              <el-form-item label="交易金额" prop="amount">
                <el-input-number
                  v-model="form.amount"
                  :precision="2"
                  :min="0.01"
                  style="width: 100%"
                  :controls="false"
                  placeholder="0.00"
                />
              </el-form-item>
            </el-col>
          </el-row>
        </template>

        <!-- Step 2: 完整信息（Step 1 或编辑模式均展示） -->
        <template v-if="step === 1 || editingId">
          <template v-if="editingId">
            <el-divider style="margin: 8px 0 16px" />
          </template>
          <el-alert
            v-if="editingId"
            type="info"
            :closable="false"
            show-icon
            title="修改金额/类型将自动联动计算并更新关联资产的账户余额"
            style="margin-bottom: 16px"
          />

          <el-row :gutter="16">
            <el-col :xs="24" :sm="14">
              <el-form-item
                :label="isTradingType(form.transaction_type) ? '投资标的资产' : '资产账户'"
                prop="asset_id"
              >
                <el-select
                  v-model="form.asset_id"
                  :placeholder="
                    isTradingType(form.transaction_type)
                      ? '选择投资标的（股票/基金/债券/加密货币）'
                      : '选择资产账户'
                  "
                  style="width: 100%"
                  filterable
                  @change="onAssetChange"
                >
                  <el-option
                    v-for="a in selectableTargetAssets"
                    :key="a.id"
                    :disabled="
                      form.transaction_type === 'sell' && !editingId && Number(a.quantity || 0) <= 0
                    "
                    :label="targetAssetOptionLabel(a)"
                    :value="a.id"
                  />
                </el-select>
              </el-form-item>
            </el-col>
            <el-col :xs="24" :sm="10">
              <el-form-item label="结算币种" prop="currency">
                <el-select v-model="form.currency" placeholder="默认 CNY" style="width: 100%">
                  <el-option v-for="cur in currencyOptions" :key="cur" :label="cur" :value="cur" />
                </el-select>
              </el-form-item>
            </el-col>
          </el-row>

          <el-row :gutter="16">
            <el-col :span="24">
              <el-form-item :label="linkedAccountLabel" prop="linked_asset_id">
                <el-select
                  v-model="form.linked_asset_id"
                  placeholder="选择资金账户（可选）"
                  clearable
                  style="width: 100%"
                  filterable
                >
                  <el-option
                    v-for="a in selectableLinkedAssets"
                    :key="a.id"
                    :disabled="a.id === form.asset_id"
                    :label="`${assetLabel(a)} (${maskAmountText(formatCurrency(a.current_value, a.currency))})`"
                    :value="a.id"
                  />
                </el-select>
              </el-form-item>
            </el-col>
          </el-row>

          <el-row :gutter="16">
            <el-col :xs="24" :sm="12">
              <el-form-item label="交易分类" prop="category_id">
                <el-cascader
                  v-model="form._catPath"
                  :options="categoryTree as any"
                  :props="{ checkStrictly: true, value: 'id', label: 'name', children: 'children' }"
                  placeholder="选择交易分类"
                  style="width: 100%"
                  clearable
                  @change="onCatChange"
                />
              </el-form-item>
            </el-col>
            <el-col :xs="24" :sm="12">
              <el-form-item label="交易日期" prop="transaction_date">
                <el-date-picker
                  v-model="form.transaction_date"
                  type="date"
                  value-format="YYYY-MM-DD"
                  style="width: 100%"
                  placeholder="选择日期"
                />
              </el-form-item>
            </el-col>
          </el-row>

          <el-form-item label="备注说明">
            <el-input
              v-model="form.note"
              type="textarea"
              :rows="2"
              placeholder="添加交易备注说明..."
            />
          </el-form-item>
        </template>
      </el-form>

      <template #footer>
        <div class="dialog-footer">
          <el-button class="cancel-btn" @click="dialogVisible = false">取消</el-button>
          <el-button v-if="!editingId && step > 0" @click="step--">上一步</el-button>
          <el-button v-if="!editingId && step === 0" type="primary" @click="nextStep"
            >下一步</el-button
          >
          <el-button v-else type="primary" class="save-btn" :loading="saving" @click="handleSubmit">
            保存记录
          </el-button>
        </div>
      </template>
    </el-dialog>

    <!-- 导入 CSV 对话框 -->
    <el-dialog
      v-model="importDialogVisible"
      title="导入交易记录 (CSV)"
      width="520px"
      class="premium-dialog"
      :show-close="false"
    >
      <div class="import-dialog-content">
        <p class="import-hint">
          CSV 格式：日期, 资产名称, 分类名称, 交易类型, 来源类型, 金额, 单价(可选), 数量(可选),
          币种, 关联资产(可选), 备注(可选)<br />
          <span class="muted-text"
            >示例：2024-01-15, 现金账户, 餐饮美食, buy, expense, 1000, 10.50, 95.24, CNY, —,
            股票买入</span
          >
        </p>
        <el-upload
          ref="uploadRef"
          action=""
          :auto-upload="false"
          :limit="1"
          accept=".csv"
          drag
          class="import-upload"
          @change="handleFileChange"
        >
          <el-icon class="el-icon--upload"><UploadFilled /></el-icon>
          <div class="el-upload__text">拖拽文件到此处，或 <em>点击选择</em></div>
          <template #tip>
            <div class="el-upload__tip">仅支持 .csv 文件，UTF-8 编码</div>
          </template>
        </el-upload>
        <div v-if="importTask.running.value" class="import-progress-box">
          <el-progress :percentage="importTask.progress.value" :stroke-width="6" />
          <div class="muted-text" style="margin-top: 6px; font-size: 12px">
            {{ importTask.message.value || '正在导入交易记录...' }}
          </div>
        </div>
        <div
          v-if="importResult"
          class="import-result"
          :class="importResult.ok ? 'success' : 'error'"
        >
          <el-icon><SuccessFilled /></el-icon>
          <span>成功导入 {{ importResult.imported }} 条，失败 {{ importResult.errors }} 条</span>
          <span v-if="importResult.errors_detail" class="import-errors">{{
            importResult.errors_detail
          }}</span>
        </div>
      </div>
      <template #footer>
        <div class="dialog-footer">
          <el-button class="cancel-btn" @click="closeImportDialog">关闭</el-button>
          <el-button
            type="primary"
            class="save-btn"
            :loading="importing"
            :disabled="!importText"
            @click="handleImport"
            >开始导入</el-button
          >
        </div>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { ref, reactive, computed, watch, onMounted, onUnmounted, nextTick } from 'vue'
import { useRoute } from 'vue-router'
import { ElMessage, ElMessageBox } from 'element-plus'
import {
  Plus,
  Download,
  Upload,
  UploadFilled,
  SuccessFilled,
  Edit,
  Delete,
} from '@element-plus/icons-vue'
import { transactionsApi } from '@/api/transactions'
import { assetsApi } from '@/api/assets'
import { useCategoryStore } from '@/stores/category'
import { formatCurrency, localToday, localThisMonth, assetLabel } from '@/utils/format'
import { maskAmountText } from '@/stores/display-settings'
import { t } from '@/utils/locale'
import PageHeader from '@/components/PageHeader.vue'
import { findCategoryPath, prepareCategoryTree } from '@/utils/category-tree'
import { useAsyncTaskProgress } from '@/composables/useAsyncTaskProgress'
import { exportChartCsv } from '@/utils/chart-export'
import SummaryCard from '@/components/SummaryCard.vue'
import type {
  Transaction,
  Asset,
  Category,
  TransactionMonthly,
  Direction,
  TransactionInput,
} from '@/types'

const route = useRoute()
const loading = ref(false)
const saving = ref(false)
const dialogVisible = ref(false)
const editingId = ref<number | null>(null)
const formRef = ref()
const step = ref(0)

const tableRef = ref()
const uploadRef = ref()
const selectedTransactions = ref<Transaction[]>([])
const isBatchDeleting = ref(false)
let isHydratingForm = false

const transactions = ref<Transaction[]>([])
const assets = ref<Asset[]>([])
const allCategories = ref<Category[]>([])
const categoryStore = useCategoryStore()

// 分页状态
const page = ref(1)
const pageSize = ref(20)
const total = ref(0)

// 本月统计（独立端点，与分页解耦）
const monthlyStats = ref<TransactionMonthly>({ total_volume: 0, inflows: 0, outflows: 0, count: 0 })

const CURRENCIES = [
  'CNY',
  'USD',
  'EUR',
  'GBP',
  'JPY',
  'HKD',
  'KRW',
  'TWD',
  'SGD',
  'AUD',
  'CAD',
] as const
const currencyOptions = [...CURRENCIES]

interface TransactionTypeOption {
  value: Transaction['transaction_type']
  label: string
  direction: Direction
  isTrading: boolean
  tagType: 'success' | 'warning' | 'danger' | 'info' | 'primary'
}

// 单源类型注册表：与后端 TX_TYPES 保持同序同步
const TRANSACTION_TYPES: TransactionTypeOption[] = [
  { value: 'deposit', label: '存入', direction: 'in', isTrading: false, tagType: 'success' },
  { value: 'withdrawal', label: '取出', direction: 'out', isTrading: false, tagType: 'danger' },
  { value: 'buy', label: '买入', direction: 'out', isTrading: true, tagType: 'primary' },
  { value: 'sell', label: '卖出', direction: 'in', isTrading: true, tagType: 'warning' },
  { value: 'transfer_in', label: '转入', direction: 'in', isTrading: false, tagType: 'success' },
  { value: 'transfer_out', label: '转出', direction: 'out', isTrading: false, tagType: 'danger' },
  { value: 'fee', label: '手续费', direction: 'out', isTrading: false, tagType: 'info' },
  { value: 'income', label: '收益', direction: 'in', isTrading: false, tagType: 'success' },
  { value: 'loss', label: '亏损', direction: 'out', isTrading: false, tagType: 'danger' },
  { value: 'interest', label: '利息', direction: 'in', isTrading: false, tagType: 'success' },
]

const transactionTypes = TRANSACTION_TYPES.map(({ value, label }) => ({ value, label }))

const filters = reactive({
  asset_id: '',
  category_id: '' as string | number,
  type: '',
  dateRange: null as string[] | null,
})

const form = reactive({
  asset_id: null as number | null,
  linked_asset_id: null as number | null,
  transaction_type: 'buy' as Transaction['transaction_type'],
  amount: 0,
  quantity: 0,
  price_per_unit: 0,
  fee: 0,
  transaction_date: localToday(),
  note: '',
  category_id: null as number | null,
  currency: 'CNY' as string,
  _catPath: [] as number[],
})

const rules = {
  asset_id: [{ required: true, message: '请选择资产账户' }],
  transaction_type: [{ required: true, message: '请选择交易类型' }],
  amount: [
    { required: true, message: '请输入交易金额' },
    { type: 'number', min: 0.01, message: '交易金额必须大于零' },
  ],
  transaction_date: [{ required: true, message: '请选择交易日期' }],
}

const categoryTree = computed(() => prepareCategoryTree(allCategories.value, 'all'))

const currentMonthPrefix = computed(() => localThisMonth())

const monthlyTotalVolume = computed(() => monthlyStats.value.total_volume)
const monthlyInflows = computed(() => monthlyStats.value.inflows)
const monthlyOutflows = computed(() => monthlyStats.value.outflows)
const monthlyCount = computed(() => monthlyStats.value.count)

const typeOption = (t: string) => TRANSACTION_TYPES.find((x) => x.value === t)

function isIncomeType(t: string) {
  return typeOption(t)?.direction === 'in'
}

function isTradingType(t: string) {
  return typeOption(t)?.isTrading ?? false
}

function typeLabel(t: string) {
  return typeOption(t)?.label || t
}

function typeTag(t: string): 'success' | 'warning' | 'danger' | 'info' | 'primary' {
  return typeOption(t)?.tagType || 'info'
}

function calculateAmount() {
  if (isTradingType(form.transaction_type)) {
    const q = Number(form.quantity) || 0
    const p = Number(form.price_per_unit) || 0
    if (q > 0 && p > 0) {
      form.amount = Number((q * p).toFixed(2))
    } else {
      form.amount = 0
    }
  }
}

watch([() => form.quantity, () => form.price_per_unit, () => form.transaction_type], () => {
  if (isHydratingForm) return
  calculateAmount()
})

const quantityUnit = computed(() => {
  const asset = assets.value.find((a) => a.id === form.asset_id)
  if (!asset) return ''
  const map: Record<string, string> = { stock: '股', fund: '份', bond: '张', crypto: '币' }
  return map[asset.asset_type ?? ''] || ''
})

const showFeeCol = computed(() => {
  if (filters.type) {
    return ['buy', 'sell', 'fee'].includes(filters.type)
  }
  return transactions.value.some(
    (t) =>
      (t.fee !== undefined && t.fee !== null && t.fee > 0) ||
      ['buy', 'sell', 'fee'].includes(t.transaction_type),
  )
})

const COMPACT_TABLE_QUERY = '(max-width: 1440px)'
const NARROW_TABLE_BREAKPOINT = 900
const isCompactTable = ref(
  typeof window !== 'undefined' && typeof window.matchMedia === 'function'
    ? window.matchMedia(COMPACT_TABLE_QUERY).matches
    : false,
)
const isNarrowTable = ref(
  typeof window !== 'undefined' ? window.innerWidth <= NARROW_TABLE_BREAKPOINT : false,
)
let compactMediaQuery: MediaQueryList | null = null
const handleCompactTableChange = (e: MediaQueryListEvent) => {
  isCompactTable.value = e.matches
}
const handleNarrowViewportResize = () => {
  if (typeof window !== 'undefined') {
    isNarrowTable.value = window.innerWidth <= NARROW_TABLE_BREAKPOINT
  }
}

const INVESTMENT_ASSET_TYPES = new Set(['stock', 'fund', 'bond', 'crypto'])

function isInvestmentAsset(a?: Asset | null): boolean {
  return Boolean(a?.asset_type && INVESTMENT_ASSET_TYPES.has(a.asset_type))
}

const selectableTargetAssets = computed(() => {
  if (isTradingType(form.transaction_type)) {
    return assets.value.filter(isInvestmentAsset)
  }
  return assets.value
})

const selectableLinkedAssets = computed(() => {
  if (isTradingType(form.transaction_type)) {
    return assets.value.filter((a) => !isInvestmentAsset(a))
  }
  return assets.value
})

const linkedAccountLabel = computed(() => {
  if (form.transaction_type === 'buy') return '资金扣款账户 (可选)'
  if (form.transaction_type === 'sell') return '资金回流账户 (可选)'
  return '资金账户 (扣款/回流账户)'
})

function targetAssetOptionLabel(a: Asset): string {
  const valText = maskAmountText(formatCurrency(a.current_value, a.currency))
  if (isTradingType(form.transaction_type)) {
    const qty = Number(a.quantity || 0)
    const suffix =
      form.transaction_type === 'sell' && !editingId.value && qty <= 0
        ? '无持仓'
        : `持仓 ${maskAmountText(String(qty))}`
    return `${assetLabel(a)} (${suffix}, ${valText})`
  }
  return `${assetLabel(a)} (${valText})`
}

function onAssetChange(assetId: number | null) {
  const asset = assets.value.find((a) => a.id === assetId)
  if (asset && asset.currency) {
    form.currency = asset.currency
  }
}

function onTransactionTypeChange(type: string) {
  if (!isTradingType(type)) {
    form.quantity = 0
    form.price_per_unit = 0
    form.fee = 0
    return
  }
  if (form.asset_id !== null) {
    const selectedTarget = assets.value.find((a) => a.id === form.asset_id)
    if (selectedTarget && !isInvestmentAsset(selectedTarget)) {
      form.asset_id = null
    }
  }
  if (form.linked_asset_id !== null) {
    const selectedLinked = assets.value.find((a) => a.id === form.linked_asset_id)
    if (selectedLinked && isInvestmentAsset(selectedLinked)) {
      form.linked_asset_id = null
    }
  }
}

function onCatChange(val: any) {
  if (Array.isArray(val) && val.length > 0) {
    form.category_id = val[val.length - 1]
  } else if (typeof val === 'number') {
    form.category_id = val
  } else {
    form.category_id = null
  }
}

function nextStep() {
  if (!form.transaction_type) {
    ElMessage.warning('请选择交易类型')
    return
  }
  if (isTradingType(form.transaction_type)) {
    if (!form.quantity || form.quantity <= 0 || !form.price_per_unit || form.price_per_unit <= 0) {
      ElMessage.warning('请填写完整的单价和数量')
      return
    }
  } else {
    if (!form.amount || form.amount <= 0) {
      ElMessage.warning('请填写交易金额')
      return
    }
  }
  step.value = 1
}

function resetFilters() {
  filters.asset_id = ''
  filters.category_id = ''
  filters.type = ''
  filters.dateRange = null
  page.value = 1
  loadData()
}

function handleSearch() {
  page.value = 1
  loadData()
}

function handleSizeChange() {
  page.value = 1
  loadData()
}

async function loadAssets() {
  try {
    const res = await assetsApi.list({ page_size: 500 })
    assets.value = res.list
  } catch {
    ElMessage.error('加载资产列表失败')
  }
}

async function loadCategories() {
  try {
    await categoryStore.loadCategories()
    allCategories.value = categoryStore.transactionCategories
  } catch {
    ElMessage.error('加载交易分类失败')
  }
}

let loadReqSeq = 0

async function loadData() {
  const reqId = ++loadReqSeq
  loading.value = true
  try {
    const params: any = { page: page.value, page_size: pageSize.value }
    if (filters.asset_id) params.asset_id = filters.asset_id
    if (filters.category_id) params.category_id = String(filters.category_id)
    if (filters.type) params.type = filters.type
    if (filters.dateRange?.[0]) params.start_date = filters.dateRange[0]
    if (filters.dateRange?.[1]) params.end_date = filters.dateRange[1]
    const res = await transactionsApi.list(params)
    if (reqId !== loadReqSeq) return
    transactions.value = res.list
    total.value = res.total
    await loadMonthly()
  } catch {
    if (reqId === loadReqSeq) {
      ElMessage.error('加载交易记录失败')
    }
  } finally {
    if (reqId === loadReqSeq) {
      loading.value = false
    }
  }
}

async function loadMonthly() {
  try {
    monthlyStats.value = await transactionsApi.monthly(currentMonthPrefix.value)
  } catch {
    monthlyStats.value = { total_volume: 0, inflows: 0, outflows: 0, count: 0 }
  }
}

function openDialog(txn?: any) {
  isHydratingForm = true
  editingId.value = txn?.id ?? null
  step.value = txn?.id ? 1 : 0
  const cur = txn?.currency ? String(txn.currency) : 'CNY'
  const parsedAssetId = txn?.asset_id ? Number(txn.asset_id) : null
  const parsedLinkedId = txn?.linked_asset_id ? Number(txn.linked_asset_id) : null
  const parsedCatId = txn?.category_id && txn.category_id !== '0' ? Number(txn.category_id) : null
  const catPath = parsedCatId ? findCategoryPath(allCategories.value, parsedCatId) : []
  Object.assign(
    form,
    txn
      ? {
          asset_id: parsedAssetId,
          linked_asset_id: parsedLinkedId,
          transaction_type: txn.transaction_type,
          amount: Number(txn.amount),
          quantity: Number(txn.quantity) || 0,
          price_per_unit: Number(txn.price_per_unit) || 0,
          fee: Number(txn.fee) || 0,
          transaction_date: txn.transaction_date || localToday(),
          note: txn.note || '',
          category_id: parsedCatId,
          currency: cur,
          _catPath: catPath.length ? catPath : parsedCatId ? [parsedCatId] : [],
        }
      : {
          asset_id: null,
          linked_asset_id: null,
          transaction_type: 'buy',
          amount: 0,
          quantity: 0,
          price_per_unit: 0,
          fee: 0,
          transaction_date: localToday(),
          note: '',
          category_id: null,
          currency: 'CNY',
          _catPath: [],
        },
  )
  nextTick(() => {
    isHydratingForm = false
  })
  if (txn && isTradingType(form.transaction_type) && form.asset_id !== null) {
    const selectedTarget = assets.value.find((a) => a.id === form.asset_id)
    if (selectedTarget && !isInvestmentAsset(selectedTarget)) {
      form.asset_id = null
      ElMessage.warning('该交易原关联资产非投资标的，请重新选择正确的投资资产')
    }
  }
  dialogVisible.value = true
}

function buildTransactionPayload(): TransactionInput {
  const payload: TransactionInput = {
    asset_id: Number(form.asset_id),
    transaction_type: form.transaction_type,
    amount: Number(form.amount),
    transaction_date: form.transaction_date,
  }
  if (form.currency) payload.currency = form.currency
  if (form.category_id) payload.category_id = Number(form.category_id)
  if (form.linked_asset_id) payload.linked_asset_id = Number(form.linked_asset_id)
  if (form.quantity) payload.quantity = Number(form.quantity)
  if (form.price_per_unit) payload.price_per_unit = Number(form.price_per_unit)
  if (form.fee) payload.fee = Number(form.fee)
  if (form.note) payload.note = form.note
  return payload
}

async function handleSubmit() {
  if (!formRef.value || saving.value) return
  if (
    !form.asset_id ||
    !form.transaction_type ||
    !form.amount ||
    form.amount <= 0 ||
    !form.transaction_date
  ) {
    ElMessage.error('请填写完整的交易信息')
    return
  }
  if (isTradingType(form.transaction_type)) {
    const targetAsset = assets.value.find((a) => a.id === Number(form.asset_id))
    if (targetAsset && !isInvestmentAsset(targetAsset)) {
      ElMessage.warning('买入/卖出交易的标的资产必须为股票、基金、债券或加密货币，不可选择资金账户')
      return
    }
    if (form.linked_asset_id) {
      const linkedAsset = assets.value.find((a) => a.id === Number(form.linked_asset_id))
      if (linkedAsset && isInvestmentAsset(linkedAsset)) {
        ElMessage.warning('资金扣款/回流账户不能选择投资标的资产')
        return
      }
    }
  }
  try {
    await formRef.value.validate()
  } catch {
    return
  }
  saving.value = true
  try {
    const payload = buildTransactionPayload()
    if (editingId.value) {
      await transactionsApi.update(editingId.value, payload)
    } else {
      await transactionsApi.create(payload)
    }
    ElMessage.success('保存成功')
    dialogVisible.value = false
    loadData()
    loadAssets()
  } catch (err: any) {
    ElMessage.error(err?.message || '保存交易失败')
  } finally {
    saving.value = false
  }
}

async function handleDelete(txn: any) {
  try {
    await ElMessageBox.confirm(`确定删除该交易记录吗？`, '提示', { type: 'warning' })
  } catch {
    return
  }
  try {
    await transactionsApi.delete(txn.id)
    ElMessage.success('删除成功')
    if (transactions.value.length === 1 && page.value > 1) {
      page.value -= 1
    }
    loadData()
    loadAssets()
  } catch {
    ElMessage.error('删除失败')
  }
}

function handleSelectionChange(rows: Transaction[]) {
  selectedTransactions.value = rows
}

function clearSelection() {
  tableRef.value?.clearSelection()
}

async function handleBatchDelete() {
  if (selectedTransactions.value.length === 0) return
  try {
    await ElMessageBox.confirm(
      `确定要删除选中的 ${selectedTransactions.value.length} 条交易记录吗？关联的资金账户余额将同步联动调整，此操作无法撤销。`,
      '批量删除确认',
      {
        confirmButtonText: '确定删除',
        cancelButtonText: '取消',
        type: 'warning',
      },
    )
    isBatchDeleting.value = true
    let successCount = 0
    let failCount = 0
    for (const item of selectedTransactions.value) {
      try {
        await transactionsApi.delete(item.id)
        successCount++
      } catch {
        failCount++
      }
    }
    if (failCount === 0) {
      ElMessage.success(`成功删除 ${successCount} 条交易记录`)
    } else {
      ElMessage.warning(`删除完成：成功 ${successCount} 条，失败 ${failCount} 条`)
    }
    clearSelection()
    loadData()
    loadAssets()
  } catch (err: any) {
    if (err !== 'cancel') {
      ElMessage.error(err?.message || '批量删除失败')
    }
  } finally {
    isBatchDeleting.value = false
  }
}

function handleBatchExport() {
  if (selectedTransactions.value.length === 0) return
  const headers = [
    '日期',
    '账户资产',
    '扣款/回流账户',
    '交易类型',
    '分类',
    '金额',
    '单价',
    '数量',
    '手续费',
    '币种',
    '备注',
  ]
  const rows = selectedTransactions.value.map((item) => [
    item.transaction_date,
    item.asset_name || '',
    item.linked_asset_name || '',
    typeLabel(item.transaction_type),
    item.category_name || '',
    item.amount,
    item.price_per_unit || '',
    item.quantity || '',
    item.fee || '',
    item.currency || 'CNY',
    item.note || '',
  ])
  const now = localToday()
  exportChartCsv(`transactions_selected_${now}.csv`, headers, rows)
  ElMessage.success(`已导出 ${selectedTransactions.value.length} 条记录`)
}

function applyRouteAssetQuery(val: unknown): boolean {
  if (typeof val === 'string' && /^[1-9]\d{0,15}$/.test(val)) {
    filters.asset_id = Number(val) as unknown as string
    return true
  }
  return false
}

watch(
  () => route?.query?.asset_id,
  (val) => {
    if (applyRouteAssetQuery(val)) {
      page.value = 1
      loadData()
    }
  },
)

onMounted(async () => {
  if (typeof window !== 'undefined') {
    if (typeof window.matchMedia === 'function') {
      compactMediaQuery = window.matchMedia(COMPACT_TABLE_QUERY)
      isCompactTable.value = compactMediaQuery.matches
      compactMediaQuery.addEventListener?.('change', handleCompactTableChange)
    }
    handleNarrowViewportResize()
    window.addEventListener('resize', handleNarrowViewportResize)
  }
  try {
    applyRouteAssetQuery(route?.query?.asset_id)
    await Promise.all([loadAssets(), loadCategories()])
    loadData()
  } catch (err) {
    console.error('[Transactions] onMounted failed:', err)
  }
})

onUnmounted(() => {
  activeImportReader?.abort()
  activeImportReader = null
  compactMediaQuery?.removeEventListener?.('change', handleCompactTableChange)
  compactMediaQuery = null
  if (typeof window !== 'undefined') {
    window.removeEventListener('resize', handleNarrowViewportResize)
  }
})

// ── Import / Export ──────────────────────────────────────────────────────────
const importDialogVisible = ref(false)
const importFile = ref<File | null>(null)
const importText = ref<string | null>(null)
const importResult = ref<{
  imported: number
  errors: number
  errors_detail?: string
  ok: boolean
} | null>(null)
const importing = ref(false)
let activeImportReader: FileReader | null = null

function closeImportDialog() {
  importTask.cancel()
  importDialogVisible.value = false
  importResult.value = null
  importFile.value = null
  importText.value = null
  uploadRef.value?.clearFiles()
}

function exportCsv() {
  transactionsApi
    .exportCsv()
    .then((blob) => {
      const url = URL.createObjectURL(blob)
      const a = document.createElement('a')
      a.href = url
      const now = localToday()
      a.download = `transactions_${now}.csv`
      document.body.appendChild(a)
      a.click()
      document.body.removeChild(a)
      URL.revokeObjectURL(url)
    })
    .catch(() => ElMessage.error('导出失败'))
}

function handleFileChange(raw: any) {
  activeImportReader?.abort()
  activeImportReader = null
  const file = raw.raw ?? null
  importFile.value = file
  importText.value = null
  importResult.value = null
  if (file) {
    const reader = new FileReader()
    activeImportReader = reader
    reader.onload = (e) => {
      if (activeImportReader !== reader) return
      activeImportReader = null
      importText.value = e.target?.result as string
    }
    reader.onerror = () => {
      if (activeImportReader !== reader) return
      activeImportReader = null
      ElMessage.error('读取 CSV 文件失败')
    }
    reader.readAsText(file, 'UTF-8')
  }
}

const importTask = useAsyncTaskProgress()

async function handleImport() {
  if (!importText.value) return
  importing.value = true
  importResult.value = null
  try {
    const text = importText.value
    const res = await importTask.run(
      (opts) => transactionsApi.importCsv(text, opts),
      '正在上传并解析交易 CSV...',
    )
    importResult.value = {
      imported: res.imported,
      errors: res.errors,
      errors_detail: res.errors_detail,
      ok: true,
    }
    if (res.errors === 0) {
      ElMessage.success(`成功导入 ${res.imported} 条记录`)
      importDialogVisible.value = false
      importFile.value = null
      importText.value = null
      importResult.value = null
      uploadRef.value?.clearFiles()
      loadData()
      loadAssets()
    }
  } catch (err: any) {
    if (importTask.isCancelledError(err)) return
    importResult.value = {
      imported: 0,
      errors: 1,
      errors_detail: err?.message || '导入失败',
      ok: false,
    }
  } finally {
    importing.value = false
  }
}
</script>

<style scoped>
.transactions-page {
  background-color: var(--mf-background);
  min-height: 100%;
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.action-btn {
  border-radius: var(--mf-radius-md);
  padding: 8px 16px;
  font-weight: 500;
}

.summary-cards {
  flex-shrink: 0;
  row-gap: 12px;
}

.summary-card-with-bar {
  position: relative;
  padding-left: 3px;
}
.summary-card-with-bar::before {
  content: '';
  position: absolute;
  left: 0;
  top: 0;
  bottom: 0;
  width: 3px;
  border-radius: 2px 0 0 2px;
}
.bar-cyan::before {
  background: var(--mf-primary);
  box-shadow: 0 0 8px var(--mf-primary-light);
}
.bar-income::before {
  background: var(--mf-income);
  box-shadow: 0 0 8px var(--mf-income-light);
}
.bar-expense::before {
  background: var(--mf-expense);
  box-shadow: 0 0 8px var(--mf-expense-light);
}
.bar-amber::before {
  background: var(--mf-warning);
  box-shadow: 0 0 8px var(--mf-warning-light);
}
.bar-neutral::before {
  background: var(--mf-border);
}

.action-icon-btn {
  background: var(--mf-surface) !important;
  border-color: var(--mf-border) !important;
  color: var(--mf-text-muted) !important;
}
.action-icon-btn:hover {
  border-color: var(--mf-border-hover) !important;
  color: var(--mf-primary) !important;
}

.summary-value {
  font-size: 22px;
  font-weight: 700;
  color: var(--mf-text-main);
}

.font-mono {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
}

.text-primary {
  color: var(--mf-primary);
}

.main-panel {
  background: var(--mf-surface);
  border-radius: var(--mf-radius-lg);
  padding: 20px 24px;
  box-shadow: var(--mf-shadow-sm);
  border: 1px solid var(--mf-border);
  display: flex;
  flex-direction: column;
}

.filter-panel {
  margin-bottom: 16px;
  flex-shrink: 0;
}

.premium-filters :deep(.el-form-item) {
  margin-bottom: 8px;
  margin-right: 16px;
}

.filter-select {
  width: 170px;
}

.filter-date {
  width: 260px;
}

.table-container {
  overflow: visible;
  display: flex;
  flex-direction: column;
}

.table-scroll-x {
  overflow-x: auto;
  width: 100%;
}

.asset-cell-stack {
  display: flex;
  flex-direction: column;
  min-width: 0;
}

.asset-main-name {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.linked-sub-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.amount-cell-stack {
  display: flex;
  flex-direction: column;
  align-items: flex-end;
  min-width: 0;
}

.trade-sub-hint {
  font-size: 11px;
  color: var(--mf-text-muted);
  white-space: nowrap;
}

.premium-table {
  --el-table-border-color: transparent;
  --el-table-header-bg-color: var(--mf-primary-light);
}
.premium-table .el-table__row {
  position: relative;
  transition: background 0.2s ease;
}
.premium-table .el-table__row:hover td:first-child::before {
  content: '';
  position: absolute;
  left: 0;
  top: 0;
  bottom: 0;
  width: 2px;
  background: var(--mf-primary);
  box-shadow: 0 0 8px var(--mf-primary-light);
  border-radius: 0 2px 2px 0;
}

.pagination-bar {
  position: sticky;
  bottom: 0;
  z-index: 10;
  background: var(--mf-table-sticky-bg);
  display: flex;
  justify-content: flex-end;
  padding: 12px 0;
  margin-top: 12px;
  border-top: 1px solid var(--mf-border);
  flex-shrink: 0;
}

.category-pill {
  background: var(--mf-primary-light);
  color: var(--mf-text-regular);
  padding: 3px 10px;
  border-radius: var(--mf-radius-pill);
  font-size: 12px;
  border: 1px solid var(--mf-primary-border);
  display: inline-flex;
  align-items: center;
}

.mono-amount {
  font-family: 'JetBrains Mono', 'Fira Code', monospace;
  font-weight: 600;
  font-size: 14px;
  color: var(--mf-text-main);
}

.trade-detail {
  font-size: 13px;
  color: var(--mf-text-muted);
  white-space: nowrap;
  word-break: keep-all;
  font-variant-numeric: tabular-nums;
}

.mono-amount {
  white-space: nowrap;
  word-break: keep-all;
  font-variant-numeric: tabular-nums;
}

.stream-table :deep(th.el-table-fixed-column--right) {
  background-color: var(--mf-table-sticky-header-bg) !important;
  z-index: 3 !important;
}

.stream-table :deep(td.el-table-fixed-column--right) {
  background-color: var(--mf-table-sticky-bg) !important;
  z-index: 2 !important;
}

.stream-table :deep(.el-table__row:hover > td.el-table-fixed-column--right) {
  background-color: var(--mf-table-sticky-hover-bg) !important;
}

.stream-table.is-scrolling-left :deep(.el-table-fixed-column--right.is-first-column),
.stream-table.is-scrolling-middle :deep(.el-table-fixed-column--right.is-first-column) {
  box-shadow: -8px 0 16px -6px rgba(0, 0, 0, 0.35);
  border-left: 1px solid var(--mf-border-subtle);
}

.price-tag {
  color: var(--mf-primary);
}
.times {
  margin: 0 4px;
  color: var(--mf-text-placeholder);
}
.qty-tag {
  color: var(--mf-success);
}
.muted-text {
  color: var(--mf-text-muted);
}

.trading-fields {
  background: var(--mf-surface-muted);
  padding: 12px 12px 0 12px;
  border-radius: var(--mf-radius-md);
  border: 1px solid var(--mf-border);
  margin-bottom: 16px;
}

.dialog-footer {
  display: flex;
  justify-content: flex-end;
  gap: 12px;
}

.import-dialog-content {
  padding: 8px 0;
}

.import-hint {
  margin: 0 0 16px;
  font-size: 13px;
  color: var(--mf-text-muted);
  line-height: 1.6;
}

.import-upload {
  width: 100%;
}

.import-upload :deep(.el-upload-dragger) {
  padding: 28px 0;
  border-radius: var(--mf-radius-md);
  border: 1px dashed var(--mf-border);
  background: var(--mf-background);
}

.import-upload :deep(.el-upload-dragger:hover) {
  border-color: var(--mf-primary);
}

.import-upload :deep(.el-icon--upload) {
  font-size: 40px;
  color: var(--mf-primary);
  margin-bottom: 12px;
}

.import-result {
  margin-top: 16px;
  padding: 12px 16px;
  border-radius: var(--mf-radius-md);
  font-size: 13px;
  display: flex;
  flex-direction: column;
  gap: 4px;
}
.import-result.success {
  background: var(--mf-success-light);
  border: 1px solid var(--mf-success-border);
  color: var(--mf-success);
}
.import-result.error {
  background: var(--mf-danger-light);
  border: 1px solid var(--mf-danger-border);
  color: var(--mf-danger);
}
.import-result .el-icon {
  font-size: 16px;
}
.import-errors {
  font-size: 12px;
  color: var(--mf-danger);
  white-space: pre-wrap;
  word-break: break-all;
}

.floating-batch-bar {
  position: fixed;
  bottom: 32px;
  left: calc(50% + var(--mf-sidebar-width, 0px) / 2);
  transform: translateX(-50%);
  z-index: var(--mf-z-floating, 120);
  display: flex;
  flex-wrap: wrap;
  justify-content: center;
  align-items: center;
  gap: 10px 20px;
  max-width: calc(100vw - 24px);
  box-sizing: border-box;
  padding: 10px 20px;
  background: var(--mf-surface-card);
  border: 1px solid var(--mf-border);
  border-radius: 40px;
  box-shadow: var(--mf-shadow-lg);
  backdrop-filter: blur(12px);
}

.batch-bar-left {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 14px;
  font-weight: 500;
  color: var(--mf-text-main);
}

.selected-badge {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 22px;
  height: 22px;
  padding: 0 6px;
  border-radius: 11px;
  background-color: var(--mf-primary, #3b82f6);
  color: #ffffff;
  font-size: 12px;
  font-weight: 600;
}

.batch-bar-actions {
  display: flex;
  align-items: center;
  gap: 10px;
}

.slide-up-enter-active,
.slide-up-leave-active {
  transition: all 0.3s cubic-bezier(0.16, 1, 0.3, 1);
}

.slide-up-enter-from,
.slide-up-leave-to {
  opacity: 0;
  transform: translate(-50%, 20px);
}

@media (max-width: 768px) {
  .filter-panel {
    position: sticky;
    top: 0;
    z-index: var(--mf-z-header, 20);
    background: var(--mf-surface);
    backdrop-filter: blur(12px);
  }
  .floating-batch-bar {
    bottom: calc(16px + env(safe-area-inset-bottom));
    padding: 10px 14px;
    border-radius: var(--mf-radius-lg);
    gap: 8px 12px;
  }
  .transactions-page {
    height: auto;
    overflow: visible;
  }
  .main-panel {
    overflow: visible;
  }
  .filter-panel .premium-filters :deep(.el-form-item) {
    width: 100%;
    margin-right: 0;
    margin-bottom: 12px;
  }
  .filter-panel :deep(.filter-select),
  .filter-panel :deep(.el-cascader),
  .filter-panel :deep(.el-select),
  .filter-panel :deep(.el-date-editor),
  .filter-date.el-date-editor--daterange {
    width: 100% !important;
    max-width: 100%;
  }
  .stream-table :deep(.el-table__body-wrapper) {
    overflow-x: auto !important;
  }
  .pagination-bar {
    position: static;
  }
}

@media (max-width: 640px) {
  .stream-table :deep(.el-table__fixed-right),
  .stream-table :deep(.el-table__fixed-right-patch),
  :deep(.el-table-fixed-column--right) {
    position: static !important;
  }
}
</style>
