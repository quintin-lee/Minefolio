<template>
  <!-- 微信 iLink 独立实例 -->
  <div class="ilink-section">
    <div class="ilink-header">
      <div class="ilink-title-row">
        <Icon icon="ri:wechat-fill" width="20" class="ilink-wechat-icon" />
        <h4>{{ t('settings.ilinkSectionTitle') }}</h4>
        <el-tag
          v-if="instance"
          size="small"
          :type="statusTagType(instance.status)"
          effect="light"
          round
        >
          {{ statusLabel(instance.status) }}
        </el-tag>
      </div>
      <p class="export-hint">{{ t('settings.ilinkSectionDesc') }}</p>
    </div>

    <el-alert
      v-if="gatewayNotConfigured"
      type="warning"
      :closable="false"
      show-icon
      style="margin-bottom: 14px"
      :title="t('settings.ilinkGatewayNotConfigured')"
    />

    <div v-if="!instance" class="ilink-empty">
      <div class="ilink-notice">
        <Icon icon="ph:info" width="16" />
        <span>{{ t('settings.ilinkDedicatedNotice') }}</span>
      </div>
      <el-button type="success" :loading="instanceBusy" @click="emit('create')">
        <Icon icon="ph:plus-bold" width="16" style="margin-right: 6px" />
        {{ t('settings.ilinkCreateBtn') }}
      </el-button>
    </div>

    <div v-else class="ilink-card">
      <!-- 扫码/登录阶段 -->
      <div v-if="isLoginStage(instance.status)" class="ilink-login-box">
        <div v-if="qrDataUrl" class="ilink-qr-wrap">
          <img :src="qrDataUrl" alt="WeChat iLink QR" class="ilink-qr-img" />
        </div>
        <div v-else class="ilink-qr-placeholder">
          <Icon icon="ph:qr-code" width="44" />
          <span>{{ t('settings.ilinkQrWaiting') }}</span>
        </div>

        <div class="ilink-login-meta">
          <p class="ilink-stage-text">{{ statusLabel(instance.status) }}</p>

          <div v-if="instance.status === 'need_verifycode'" class="ilink-verify-row">
            <el-input
              :model-value="verifyCodeInput"
              maxlength="8"
              :placeholder="t('settings.ilinkVerifyPlaceholder')"
              style="max-width: 220px"
              @update:model-value="emit('update:verifyCodeInput', String($event ?? ''))"
              @keyup.enter="emit('submitVerifyCode')"
            />
            <el-button type="primary" :loading="instanceBusy" @click="emit('submitVerifyCode')">
              {{ t('settings.ilinkSubmitVerify') }}
            </el-button>
          </div>
        </div>
      </div>

      <!-- 异常信息 -->
      <el-alert
        v-if="instance.last_error"
        type="error"
        :closable="false"
        show-icon
        style="margin-bottom: 12px"
        :title="instance.last_error"
      />

      <!-- 运行信息 -->
      <div
        v-if="instance.ilink_bot_id || instance.im_user_id || instance.last_seen_at"
        class="ilink-meta-grid"
      >
        <div v-if="instance.ilink_bot_id" class="ilink-meta-item">
          <span class="meta-label">{{ t('settings.ilinkBotId') }}</span>
          <span class="mono">{{ instance.ilink_bot_id }}</span>
        </div>
        <div v-if="instance.im_user_id" class="ilink-meta-item">
          <span class="meta-label">{{ t('settings.ilinkOwnerWechat') }}</span>
          <span class="mono">{{ instance.im_user_id }}</span>
        </div>
        <div v-if="instance.last_seen_at" class="ilink-meta-item">
          <span class="meta-label">{{ t('settings.ilinkLastSeen') }}</span>
          <span>{{ formatTime(instance.last_seen_at) }}</span>
        </div>
      </div>

      <!-- 记账能力开关（仅运行中的实例可切换） -->
      <div v-if="instance.status === 'active'" class="ilink-capability-row">
        <div class="ilink-capability-info">
          <span class="meta-label">{{ t('settings.ilinkCapability') }}</span>
          <span class="ilink-capability-value">
            {{
              bookkeepingEnabled
                ? t('settings.ilinkCapabilityConfirm')
                : t('settings.ilinkCapabilityReadonly')
            }}
          </span>
          <div class="ilink-capability-hint">{{ t('settings.ilinkCapabilityHint') }}</div>
        </div>
        <el-popconfirm
          v-if="!bookkeepingEnabled"
          :title="t('settings.ilinkCapabilityEnableConfirm')"
          :confirm-button-text="t('settings.ilinkCapabilityEnableBtn')"
          @confirm="emit('changeCapability', true)"
        >
          <template #reference>
            <el-button size="small" type="primary" plain :loading="instanceBusy">
              {{ t('settings.ilinkCapabilityEnableBtn') }}
            </el-button>
          </template>
        </el-popconfirm>
        <el-button
          v-else
          size="small"
          plain
          :loading="instanceBusy"
          @click="emit('changeCapability', false)"
        >
          {{ t('settings.ilinkCapabilityDisableBtn') }}
        </el-button>
      </div>

      <!-- 操作按钮 -->
      <div class="ilink-actions">
        <el-button
          v-if="instance.status !== 'disabled'"
          size="small"
          :loading="instanceBusy"
          @click="emit('relogin')"
        >
          <Icon icon="ph:qr-code-bold" width="14" style="margin-right: 4px" />
          {{ t('settings.ilinkRelogin') }}
        </el-button>

        <el-button
          v-if="instance.status === 'disabled' || !instance.enabled"
          size="small"
          type="primary"
          :loading="instanceBusy"
          @click="emit('enable')"
        >
          {{ t('settings.ilinkEnable') }}
        </el-button>
        <el-button
          v-else
          size="small"
          type="warning"
          plain
          :loading="instanceBusy"
          @click="emit('disable')"
        >
          {{ t('settings.ilinkDisable') }}
        </el-button>

        <el-popconfirm
          :title="t('settings.ilinkDeleteConfirm')"
          confirm-button-type="danger"
          @confirm="emit('delete')"
        >
          <template #reference>
            <el-button size="small" type="danger" plain :loading="instanceBusy">
              {{ t('settings.ilinkDelete') }}
            </el-button>
          </template>
        </el-popconfirm>
      </div>
    </div>
    <div
      v-if="instanceTotal > instancePageSize"
      style="display: flex; justify-content: flex-end; margin-top: 8px"
    >
      <el-pagination
        :current-page="instancePage"
        :page-size="instancePageSize"
        :total="instanceTotal"
        :page-sizes="[10, 20, 50]"
        layout="total, prev, pager, next"
        background
        size="small"
        @update:current-page="emit('update:instancePage', $event)"
        @update:page-size="emit('update:instancePageSize', $event)"
        @current-change="emit('pageChange')"
      />
    </div>
  </div>
</template>

<script setup lang="ts">
import { Icon } from '@iconify/vue'
import { t } from '@/utils/locale'
import type { ImBotInstance } from '@/types'
import {
  isLoginStage,
  statusLabel,
  statusTagType,
  formatTime,
} from '@/composables/useImBotSettings'

defineProps<{
  instance: ImBotInstance | null
  instancePage: number
  instancePageSize: number
  instanceTotal: number
  instanceBusy: boolean
  gatewayNotConfigured: boolean
  verifyCodeInput: string
  qrDataUrl: string
  bookkeepingEnabled: boolean
}>()

const emit = defineEmits<{
  'update:verifyCodeInput': [val: string]
  'update:instancePage': [page: number]
  'update:instancePageSize': [size: number]
  create: []
  relogin: []
  submitVerifyCode: []
  enable: []
  disable: []
  delete: []
  changeCapability: [enabled: boolean]
  pageChange: []
}>()
</script>

<style scoped>
.export-hint {
  margin: 0;
  font-size: 13px;
  color: var(--mf-text-muted);
  line-height: 1.5;
}

.ilink-section {
  background: var(--mf-card-bg, #ffffff);
  border: 1px solid var(--mf-border, #e5e7eb);
  border-radius: 12px;
  padding: 18px 20px;
  margin-bottom: 24px;
}

.ilink-header {
  margin-bottom: 14px;
}

.ilink-title-row {
  display: flex;
  align-items: center;
  gap: 8px;
  margin-bottom: 6px;
}

.ilink-title-row h4 {
  margin: 0;
  font-size: 14px;
  font-weight: 600;
  color: var(--mf-text-main);
}

.ilink-wechat-icon {
  color: #07c160;
}

.ilink-empty {
  display: flex;
  justify-content: space-between;
  align-items: center;
  gap: 16px;
  flex-wrap: wrap;
}

.ilink-notice {
  display: flex;
  align-items: center;
  gap: 8px;
  font-size: 13px;
  color: var(--mf-text-muted);
}

.ilink-login-box {
  display: flex;
  align-items: center;
  gap: 20px;
  margin-bottom: 14px;
  flex-wrap: wrap;
}

.ilink-qr-wrap {
  padding: 8px;
  background: #ffffff;
  border: 1px solid var(--mf-border, #e5e7eb);
  border-radius: 10px;
}

.ilink-qr-img {
  width: 200px;
  height: 200px;
  display: block;
}

.ilink-qr-placeholder {
  width: 200px;
  height: 200px;
  border: 1px dashed var(--mf-border, #d1d5db);
  border-radius: 10px;
  display: flex;
  flex-direction: column;
  align-items: center;
  justify-content: center;
  gap: 8px;
  padding: 12px;
  text-align: center;
  font-size: 12px;
  color: var(--mf-text-muted);
}

.ilink-login-meta {
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.ilink-stage-text {
  margin: 0;
  font-size: 14px;
  font-weight: 500;
  color: var(--mf-text-main);
}

.ilink-verify-row {
  display: flex;
  align-items: center;
  gap: 10px;
}

.ilink-meta-grid {
  display: flex;
  flex-wrap: wrap;
  gap: 16px 28px;
  margin-bottom: 14px;
  font-size: 13px;
}

.ilink-meta-item {
  display: flex;
  align-items: center;
  gap: 8px;
}

.meta-label {
  color: var(--mf-text-muted);
}

.ilink-capability-row {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 16px;
  flex-wrap: wrap;
  padding: 10px 12px;
  margin-bottom: 14px;
  border: 1px solid var(--el-border-color-lighter);
  border-radius: 8px;
}

.ilink-capability-info {
  display: flex;
  flex-direction: column;
  gap: 4px;
  font-size: 13px;
  min-width: 0;
}

.ilink-capability-value {
  font-weight: 600;
}

.ilink-capability-hint {
  color: var(--mf-text-muted);
  font-size: 12px;
  line-height: 1.5;
  max-width: 520px;
}

.ilink-actions {
  display: flex;
  align-items: center;
  gap: 10px;
  flex-wrap: wrap;
}

.mono {
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
}
</style>
