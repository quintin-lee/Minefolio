<template>
  <div class="panel-container">
    <div class="panel-header">
      <div class="header-main">
        <h3>{{ t('settings.imBotTitle') }}</h3>
        <p class="export-hint">{{ t('settings.imBotDesc') }}</p>
      </div>
      <div class="header-actions">
        <el-button
          type="primary"
          class="action-btn"
          :loading="generating"
          @click="handleGenerateToken"
        >
          <Icon icon="ph:key-bold" width="16" style="margin-right: 6px" />
          {{ t('settings.generateBindToken') }}
        </el-button>
        <el-button :loading="loading" @click="handleRefreshAll">
          <Icon icon="ph:arrows-clockwise" width="16" style="margin-right: 6px" />
          {{ t('common.refresh') }}
        </el-button>
      </div>
    </div>

    <!-- 待确认记账草案 -->
    <ImPendingActionsPanel ref="pendingPanelRef" :highlight-code="highlightCode" />

    <!-- 微信 iLink 独立实例 -->
    <ImBotIlinkSection
      v-model:verify-code-input="verifyCodeInput"
      v-model:instance-page="instancePage"
      v-model:instance-page-size="instancePageSize"
      :instance="instance"
      :instance-total="instanceTotal"
      :instance-busy="instanceBusy"
      :gateway-not-configured="gatewayNotConfigured"
      :qr-data-url="qrDataUrl"
      :bookkeeping-enabled="bookkeepingEnabled"
      @create="handleCreateInstance"
      @relogin="handleReloginInstance"
      @submit-verify-code="handleSubmitVerifyCode"
      @enable="handleEnableInstance"
      @disable="handleDisableInstance"
      @delete="handleDeleteInstance"
      @change-capability="handleCapabilityChange"
      @page-change="fetchInstances"
    />

    <!-- 绑定码展示区域 -->
    <ImBotBindTokenCard
      :bind-token="bindToken"
      :remaining-seconds="remainingSeconds"
      :formatted-remaining-time="formattedRemainingTime"
      @copy="copyBindCommand"
    />

    <!-- 已绑定账号表格 -->
    <div class="bindings-table-section">
      <div class="section-title-row">
        <h4>{{ t('settings.boundAccounts') }}</h4>
        <el-tag size="small" type="info" round>{{ bindingsTotal }}</el-tag>
      </div>

      <div class="bindings-table-scroll">
        <el-table
          v-loading="loading"
          :data="bindings"
          style="width: 100%"
          :empty-text="t('settings.noBindings')"
          class="bindings-table"
        >
          <el-table-column prop="platform" :label="t('settings.imPlatform')" width="140">
            <template #default="{ row }">
              <div class="platform-badge">
                <Icon
                  :icon="row.platform === 'qq' ? 'ri:qq-fill' : 'ri:wechat-fill'"
                  width="18"
                  :class="row.platform"
                />
                <span class="platform-name">{{
                  row.platform === 'qq'
                    ? 'QQ'
                    : row.platform === 'wechat'
                      ? t('settings.imBotPlatformWechat')
                      : row.platform
                }}</span>
              </div>
            </template>
          </el-table-column>

          <el-table-column
            prop="im_user_id"
            :label="t('settings.imUserId')"
            min-width="200"
            show-overflow-tooltip
          >
            <template #default="{ row }">
              <span class="mono user-id-text">{{ row.im_user_id }}</span>
            </template>
          </el-table-column>

          <el-table-column prop="scope" :label="t('settings.imScope')" width="260">
            <template #default="{ row }">
              <div class="scope-cell">
                <el-tag
                  size="small"
                  :type="row.scope === 'query+confirm' ? 'warning' : 'success'"
                  effect="plain"
                >
                  <Icon icon="ph:lock-key-bold" width="12" style="margin-right: 4px" />
                  {{
                    row.scope === 'query+confirm'
                      ? t('settings.imScopeQueryConfirm')
                      : row.scope === 'readonly'
                        ? t('settings.imScopeReadonly')
                        : row.scope
                  }}
                </el-tag>
                <el-popconfirm
                  v-if="row.scope !== 'query+confirm'"
                  :title="t('settings.imBindingCapabilityEnableConfirm')"
                  :confirm-button-text="t('settings.imBindingCapabilityEnableBtn')"
                  @confirm="handleBindingCapabilityChange(row.platform, row.im_user_id, true)"
                >
                  <template #reference>
                    <el-button
                      type="primary"
                      link
                      size="small"
                      :loading="updatingBindingKey === `${row.platform}:${row.im_user_id}`"
                    >
                      {{ t('settings.imBindingCapabilityEnableBtn') }}
                    </el-button>
                  </template>
                </el-popconfirm>
                <el-button
                  v-else
                  link
                  size="small"
                  :loading="updatingBindingKey === `${row.platform}:${row.im_user_id}`"
                  @click="handleBindingCapabilityChange(row.platform, row.im_user_id, false)"
                >
                  {{ t('settings.imBindingCapabilityDisableBtn') }}
                </el-button>
              </div>
            </template>
          </el-table-column>

          <el-table-column prop="created_at" :label="t('settings.imCreatedAt')" width="180">
            <template #default="{ row }">
              <span class="text-muted">{{ formatTime(row.created_at) }}</span>
            </template>
          </el-table-column>

          <el-table-column :label="t('common.actions')" width="120" align="right">
            <template #default="{ row }">
              <el-popconfirm
                :title="
                  t('settings.unbindConfirm', {
                    platform: row.platform.toUpperCase(),
                    id: row.im_user_id,
                  })
                "
                confirm-button-type="danger"
                @confirm="handleUnbind(row.platform, row.im_user_id)"
              >
                <template #reference>
                  <el-button
                    type="danger"
                    link
                    size="small"
                    :loading="unbindingKey === `${row.platform}:${row.im_user_id}`"
                  >
                    <Icon icon="ph:link-break-bold" width="14" style="margin-right: 4px" />
                    {{ t('settings.unbind') }}
                  </el-button>
                </template>
              </el-popconfirm>
            </template>
          </el-table-column>
        </el-table>
      </div>
      <div v-if="bindingsTotal > 0" class="pagination-bar">
        <el-pagination
          v-model:current-page="bindingsPage"
          v-model:page-size="bindingsPageSize"
          :total="bindingsTotal"
          :page-sizes="[10, 20, 50]"
          layout="total, sizes, prev, pager, next"
          background
          size="small"
          @current-change="fetchBindings"
          @size-change="handleBindingsSizeChange"
        />
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { Icon } from '@iconify/vue'
import { t } from '@/utils/locale'
import ImBotIlinkSection from '@/components/settings/ImBotIlinkSection.vue'
import ImBotBindTokenCard from '@/components/settings/ImBotBindTokenCard.vue'
import ImPendingActionsPanel from '@/components/settings/ImPendingActionsPanel.vue'
import { useImBotSettings, formatTime } from '@/composables/useImBotSettings'

defineProps<{
  highlightCode?: string
}>()

const pendingPanelRef = ref<{ refresh: () => Promise<void> } | null>(null)

const {
  loading,
  generating,
  bindings,
  bindingsPage,
  bindingsPageSize,
  bindingsTotal,
  bindToken,
  remainingSeconds,
  unbindingKey,
  updatingBindingKey,
  instance,
  instancePage,
  instancePageSize,
  instanceTotal,
  instanceBusy,
  gatewayNotConfigured,
  verifyCodeInput,
  qrDataUrl,
  formattedRemainingTime,
  bookkeepingEnabled,
  fetchInstances,
  fetchBindings,
  handleBindingsSizeChange,
  refreshAll,
  handleCapabilityChange,
  handleCreateInstance,
  handleReloginInstance,
  handleSubmitVerifyCode,
  handleEnableInstance,
  handleDisableInstance,
  handleDeleteInstance,
  handleGenerateToken,
  copyBindCommand,
  handleUnbind,
  handleBindingCapabilityChange,
} = useImBotSettings()

async function handleRefreshAll() {
  await Promise.all([refreshAll(), pendingPanelRef.value?.refresh() ?? Promise.resolve()])
}
</script>

<style scoped>
.panel-container {
  padding: 24px;
}

.panel-header {
  display: flex;
  justify-content: space-between;
  align-items: flex-start;
  gap: 16px;
  margin-bottom: 20px;
}

.header-main h3 {
  margin: 0 0 6px 0;
  font-size: 16px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.export-hint {
  margin: 0;
  font-size: 13px;
  color: var(--mf-text-muted);
  line-height: 1.5;
}

.header-actions {
  display: flex;
  align-items: center;
  gap: 10px;
  flex-shrink: 0;
}

.bindings-table-section {
  background: var(--mf-card-bg);
  border: 1px solid var(--mf-border);
  border-radius: 12px;
  padding: 18px 20px;
}

.bindings-table-scroll {
  overflow-x: auto;
  width: 100%;
  margin-top: 12px;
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

@media (max-width: 768px) {
  .pagination-bar {
    position: static;
  }
}

.section-title-row {
  display: flex;
  align-items: center;
  gap: 8px;
}

.section-title-row h4 {
  margin: 0;
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.platform-badge {
  display: flex;
  align-items: center;
  gap: 8px;
}

.platform-badge .qq {
  color: #12b7f5;
}

.platform-badge .wechat {
  color: #07c160;
}

.platform-name {
  font-size: 13px;
  font-weight: 500;
}

.user-id-text {
  font-size: 13px;
  color: var(--mf-text-main);
}

.scope-cell {
  display: flex;
  align-items: center;
  gap: 8px;
  flex-wrap: wrap;
}

.mono {
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
}

.text-muted {
  font-size: 13px;
  color: var(--mf-text-muted);
}
</style>
