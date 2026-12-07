<template>
  <div class="vector-settings-section">
    <el-divider content-position="left">{{ t('settingsAi.vector.divider') }}</el-divider>

    <el-form-item :label="t('settingsAi.vector.driverLabel')">
      <el-select
        :model-value="modelValue.driver"
        style="width: 100%"
        @update:model-value="updateField('driver', $event)"
      >
        <el-option :label="t('settingsAi.vector.driverNone')" value="none" />
        <el-option :label="t('settingsAi.vector.driverQdrant')" value="qdrant" />
      </el-select>
    </el-form-item>

    <template v-if="modelValue.driver === 'qdrant'">
      <el-form-item :label="t('settingsAi.vector.endpointLabel')">
        <el-input
          :model-value="modelValue.endpoint"
          :placeholder="t('settingsAi.vector.endpointPlaceholder')"
          @update:model-value="updateField('endpoint', $event)"
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.vector.apiKeyLabel')">
        <el-input
          :model-value="modelValue.api_key"
          type="password"
          show-password
          :placeholder="
            modelValue.has_api_key
              ? t('settingsAi.vector.apiKeyConfiguredPlaceholder')
              : t('settingsAi.vector.apiKeyOptionalPlaceholder')
          "
          @update:model-value="updateField('api_key', $event)"
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.vector.collectionLabel')">
        <el-input
          :model-value="modelValue.collection"
          :placeholder="t('settingsAi.vector.collectionPlaceholder')"
          @update:model-value="updateField('collection', $event)"
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.vector.embeddingProviderLabel')">
        <el-select
          :model-value="modelValue.embedding_provider"
          clearable
          :placeholder="t('settingsAi.vector.embeddingProviderPlaceholder')"
          style="width: 100%"
          @update:model-value="updateField('embedding_provider', $event ?? '')"
        >
          <el-option
            v-for="p in validProviders"
            :key="p.id"
            :label="`${p.name || p.id} (${p.id})`"
            :value="p.id"
          />
        </el-select>
      </el-form-item>
      <el-form-item :label="t('settingsAi.vector.embeddingBaseUrlLabel')">
        <el-input
          :model-value="modelValue.embedding_base_url"
          :placeholder="t('settingsAi.vector.embeddingBaseUrlPlaceholder')"
          @update:model-value="updateField('embedding_base_url', $event)"
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.vector.embeddingApiKeyLabel')">
        <el-input
          :model-value="modelValue.embedding_api_key"
          type="password"
          show-password
          :placeholder="
            modelValue.has_embedding_api_key
              ? t('settingsAi.vector.embeddingApiKeyConfiguredPlaceholder')
              : t('settingsAi.vector.embeddingApiKeyOptionalPlaceholder')
          "
          @update:model-value="updateField('embedding_api_key', $event)"
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.vector.embeddingModelLabel')">
        <el-input
          :model-value="modelValue.embedding_model"
          :placeholder="t('settingsAi.vector.embeddingModelPlaceholder')"
          @update:model-value="updateField('embedding_model', $event)"
        />
      </el-form-item>
      <el-form-item :label="t('settingsAi.vector.embeddingDimLabel')">
        <el-input-number
          :model-value="modelValue.embedding_dim"
          :min="0"
          :max="8192"
          :step="128"
          @update:model-value="updateField('embedding_dim', $event ?? 0)"
        />
        <span class="dim-hint">{{ t('settingsAi.vector.embeddingDimHint') }}</span>
      </el-form-item>
      <el-form-item>
        <div class="vec-test-block">
          <div class="vec-test-row">
            <el-button size="small" :loading="testing" @click="runTest">{{
              t('settingsAi.vector.testBtn')
            }}</el-button>
            <span v-if="testSummary" class="vec-test-msg" :class="{ 'is-ok': testOk }">
              {{ testSummary }}
            </span>
          </div>
          <div class="vec-privacy-hint">
            {{ t('settingsAi.vector.privacyHint') }}
          </div>
        </div>
      </el-form-item>
    </template>
  </div>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import type { AiVectorSettings } from '@/api/ai'
import { aiMemoryApi } from '@/api/ai-memory'
import { useI18n } from '@/composables/useI18n'
import { encryptText } from '@/utils/crypto'

const { t } = useI18n()

const props = defineProps<{
  modelValue: AiVectorSettings
  providers: { id: string; name: string }[]
}>()

const emit = defineEmits<{
  'update:modelValue': [value: AiVectorSettings]
}>()

const validProviders = computed(() => props.providers.filter((p) => p.id?.trim()))

function updateField<K extends keyof AiVectorSettings>(key: K, value: AiVectorSettings[K]) {
  emit('update:modelValue', {
    ...props.modelValue,
    [key]: value,
  })
}

const testing = ref(false)
const testOk = ref(false)
const testSummary = ref('')

async function runTest() {
  testing.value = true
  testSummary.value = ''
  try {
    const payload: Record<string, unknown> = {
      driver: props.modelValue.driver,
      endpoint: props.modelValue.endpoint,
      collection: props.modelValue.collection || 'minefolio_memories',
      embedding_provider: props.modelValue.embedding_provider,
      embedding_base_url: props.modelValue.embedding_base_url,
      embedding_model: props.modelValue.embedding_model,
      embedding_dim: props.modelValue.embedding_dim || 0,
    }
    if (props.modelValue.api_key?.trim()) {
      payload.api_key_enc = await encryptText(props.modelValue.api_key.trim())
    }
    if (props.modelValue.embedding_api_key?.trim()) {
      payload.embedding_api_key_enc = await encryptText(props.modelValue.embedding_api_key.trim())
    }
    const res = await aiMemoryApi.testVectorConnection(payload)
    testOk.value = Boolean(res.qdrant_ok && res.embedding_ok)
    testSummary.value = testOk.value
      ? t('settingsAi.vector.testSuccess', {
          dim: res.embedding_dim,
          endpointType: res.embedding_is_local
            ? t('settingsAi.vector.localEndpoint')
            : t('settingsAi.vector.cloudEndpoint'),
        })
      : t('settingsAi.vector.testPartialFailure', {
          qdrant: res.qdrant_ok
            ? t('settingsAi.vector.statusOk')
            : res.qdrant_error || t('settingsAi.vector.statusFail'),
          embedding: res.embedding_ok
            ? t('settingsAi.vector.statusOk')
            : res.embedding_error || t('settingsAi.vector.statusFail'),
        })
  } catch (err: unknown) {
    testOk.value = false
    testSummary.value =
      err instanceof Error ? err.message : t('settingsAi.vector.testFailedFallback')
  } finally {
    testing.value = false
  }
}
</script>

<style scoped>
.vector-settings-section :deep(.el-form-item__label) {
  height: auto;
  min-height: 32px;
  line-height: 1.4;
  align-items: center;
}

.dim-hint {
  margin-left: 10px;
  font-size: 12px;
  color: var(--mf-text-muted);
}

.vec-test-block {
  width: 100%;
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.vec-test-row {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px;
}

.vec-test-msg {
  font-size: 12px;
  color: var(--el-color-danger);
}

.vec-test-msg.is-ok {
  color: var(--el-color-success);
}

.vec-privacy-hint {
  margin-top: 0;
  font-size: 12px;
  color: var(--mf-text-secondary);
  line-height: 1.45;
}
</style>
