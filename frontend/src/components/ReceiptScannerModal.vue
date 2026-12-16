<template>
  <el-dialog
    v-model="visible"
    title="AI 发票 / 票据拍照记账"
    width="700px"
    destroy-on-close
    append-to-body
    class="receipt-scanner-dialog"
  >
    <!-- AI Model Info / Selector Bar -->
    <div v-if="aiProviders.length > 0" class="model-info-bar">
      <div class="model-info-left">
        <span class="label">AI 视觉模型:</span>
        <el-select
          v-model="selectedModel"
          size="small"
          style="width: 200px; max-width: 100%"
          placeholder="选择模型"
        >
          <el-option-group v-for="prov in aiProviders" :key="prov.id" :label="prov.name || prov.id">
            <el-option v-for="m in prov.models || []" :key="m" :label="m" :value="m" />
          </el-option-group>
        </el-select>
      </div>
      <router-link
        :to="isMobileMode() ? '/m/settings' : '/settings'"
        class="settings-link"
        @click="visible = false"
      >
        配置 AI 模型
      </router-link>
    </div>

    <div v-if="!imagePreview && !scanning" class="upload-zone" tabindex="0" @paste="handlePaste">
      <el-upload
        drag
        action="#"
        :auto-upload="false"
        :show-file-list="false"
        accept="image/*"
        :on-change="handleFileChange"
        class="receipt-uploader"
      >
        <el-icon class="el-icon--upload"><UploadFilled /></el-icon>
        <div class="el-upload__text">拖拽票据/发票图片到此处，或 <em>点击上传</em></div>
        <template #tip>
          <div class="el-upload__tip">
            支持 JPG、PNG、WebP、发票截图等，也可直接在此窗口按 Ctrl+V 粘贴截图
          </div>
        </template>
      </el-upload>

      <div class="camera-action-row">
        <label class="camera-btn el-button el-button--primary">
          <el-icon><Camera /></el-icon>
          <span>拍照 / 拍照上传</span>
          <input
            type="file"
            accept="image/*"
            capture="environment"
            style="display: none"
            @change="handleCameraCapture"
          />
        </label>
      </div>
    </div>

    <!-- Scanning Loading State -->
    <div v-else-if="scanning" class="scanning-state">
      <div class="preview-box">
        <img :src="imagePreview" alt="票据预览" class="scan-image" />
        <div class="scanner-laser"></div>
      </div>
      <div class="scan-status-text">
        <el-icon class="is-loading"><Loading /></el-icon>
        <span>AI 正在多模态智能识别票据、商户、金额及分类...</span>
      </div>
    </div>

    <!-- Recognition Result and Form -->
    <div v-else class="result-layout">
      <div class="result-preview-pane">
        <img :src="imagePreview" alt="票据预览" class="result-thumbnail" />
        <div class="re-upload-bar">
          <el-button size="small" text @click="resetUpload">重新上传</el-button>
          <el-tag v-if="confidence" size="small" type="success" effect="plain">
            置信度 {{ Math.round(confidence * 100) }}%
          </el-tag>
        </div>
      </div>

      <div class="result-form-pane">
        <el-form ref="formRef" :model="form" :rules="formRules" label-width="85px" size="default">
          <el-form-item label="类型" prop="expense_type">
            <el-radio-group v-model="form.expense_type">
              <el-radio-button value="expense">支出</el-radio-button>
              <el-radio-button value="income">收入</el-radio-button>
            </el-radio-group>
          </el-form-item>

          <el-form-item label="金额" prop="amount">
            <el-input-number
              v-model="form.amount"
              :precision="2"
              :step="1"
              :min="0.01"
              style="width: 100%"
              placeholder="0.00"
            />
          </el-form-item>

          <el-form-item label="记账日期" prop="expense_date">
            <el-date-picker
              v-model="form.expense_date"
              type="datetime"
              value-format="YYYY-MM-DD HH:mm:ss"
              placeholder="选择记账日期"
              style="width: 100%"
            />
          </el-form-item>

          <el-form-item label="分类" prop="category_id">
            <el-cascader
              v-model="catPath"
              :options="categoryTree"
              :props="{ value: 'id', label: 'name', children: 'children', checkStrictly: true }"
              placeholder="选择或匹配分类"
              style="width: 100%"
              @change="handleCatChange"
            />
          </el-form-item>

          <el-form-item label="资金账户" prop="asset_id">
            <el-select v-model="form.asset_id" placeholder="选择支付或入账账户" style="width: 100%">
              <el-option
                v-for="asset in assets"
                :key="asset.id"
                :label="`${assetLabel(asset)} (${asset.asset_type})`"
                :value="asset.id"
              />
            </el-select>
          </el-form-item>

          <el-form-item label="商家/对方">
            <el-input v-model="form.counterparty" placeholder="商户或交易对手名称" />
          </el-form-item>

          <el-form-item label="备注说明">
            <el-input v-model="form.note" type="textarea" :rows="2" placeholder="商品详情或备注" />
          </el-form-item>
        </el-form>
      </div>
    </div>

    <template #footer>
      <div class="dialog-footer">
        <el-button @click="visible = false">取消</el-button>
        <el-button
          v-if="imagePreview && !scanning"
          type="primary"
          :loading="saving"
          @click="handleSave"
        >
          确认记账
        </el-button>
      </div>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { UploadFilled, Camera, Loading } from '@element-plus/icons-vue'
import { assetLabel } from '@/utils/format'
import { isMobileMode } from '@/utils/http'
import { useReceiptScanner } from '@/composables/useReceiptScanner'

const props = defineProps<{
  modelValue: boolean
}>()

const emit = defineEmits<{
  (e: 'update:modelValue', val: boolean): void
  (e: 'created'): void
}>()

const visible = computed({
  get: () => props.modelValue,
  set: (val: boolean) => emit('update:modelValue', val),
})

const {
  assets,
  aiProviders,
  selectedModel,
  scanning,
  saving,
  imagePreview,
  confidence,
  catPath,
  formRef,
  form,
  formRules,
  categoryTree,
  handleCatChange,
  resetUpload,
  handleFileChange,
  handleCameraCapture,
  handlePaste,
  handleSave,
} = useReceiptScanner(visible, () => emit('created'))
</script>

<style scoped>
.receipt-scanner-dialog :deep(.el-dialog__body) {
  padding: 16px 24px;
}

.model-info-bar {
  display: flex;
  justify-content: space-between;
  align-items: center;
  padding: 8px 12px;
  background: var(--mf-surface-muted);
  border: 1px solid var(--mf-border);
  border-radius: 8px;
  margin-bottom: 16px;
  font-size: 13px;
}

.model-info-left {
  display: flex;
  align-items: center;
  gap: 8px;
}

.model-info-left .label {
  color: var(--mf-text-muted);
}

.settings-link {
  color: var(--el-color-primary, var(--mf-accent));
  text-decoration: none;
  font-size: 12px;
}

.settings-link:hover {
  text-decoration: underline;
}

.upload-zone {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 16px;
  outline: none;
}

.receipt-uploader {
  width: 100%;
}

.receipt-uploader :deep(.el-upload-dragger) {
  padding: 36px 16px;
  border-radius: 12px;
  background: var(--mf-surface-card);
  border: 2px dashed var(--mf-border);
}

.camera-action-row {
  display: flex;
  justify-content: center;
  margin-top: 8px;
}

.camera-btn {
  display: inline-flex;
  align-items: center;
  gap: 8px;
  cursor: pointer;
}

.scanning-state {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 20px;
  padding: 24px 0;
}

.preview-box {
  position: relative;
  width: 240px;
  height: 320px;
  border-radius: 12px;
  overflow: hidden;
  box-shadow: var(--mf-shadow-md);
  background: #000;
}

.scan-image {
  width: 100%;
  height: 100%;
  object-fit: cover;
  opacity: 0.85;
}

.scanner-laser {
  position: absolute;
  top: 0;
  left: 0;
  right: 0;
  height: 3px;
  background: linear-gradient(90deg, transparent, var(--mf-accent), var(--mf-violet), transparent);
  box-shadow: 0 0 12px var(--mf-accent);
  animation: laserScan 2s ease-in-out infinite alternate;
}

@keyframes laserScan {
  0% {
    top: 0;
  }
  100% {
    top: calc(100% - 3px);
  }
}

.scan-status-text {
  display: flex;
  align-items: center;
  gap: 8px;
  color: var(--mf-text-secondary);
  font-size: 14px;
}

.result-layout {
  display: grid;
  grid-template-columns: 200px 1fr;
  gap: 24px;
}

.result-preview-pane {
  display: flex;
  flex-direction: column;
  gap: 12px;
  align-items: center;
}

.result-thumbnail {
  width: 100%;
  max-height: 280px;
  object-fit: contain;
  border-radius: 8px;
  border: 1px solid var(--mf-border);
  background: var(--mf-surface-muted);
}

.re-upload-bar {
  display: flex;
  justify-content: space-between;
  width: 100%;
  align-items: center;
}

.result-form-pane {
  flex: 1;
}

@media (max-width: 768px) {
  .receipt-scanner-dialog :deep(.el-dialog__body) {
    padding: 12px 14px;
  }
  .model-info-bar {
    flex-wrap: wrap;
    gap: 8px;
  }
  .result-layout {
    grid-template-columns: 1fr;
    gap: 14px;
  }
  .result-preview-pane {
    width: 100%;
  }
  .result-thumbnail {
    max-height: 180px;
  }
}
</style>
