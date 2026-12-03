<template>
  <div class="vector-settings-section">
    <el-divider content-position="left">长期记忆外部向量索引 (Qdrant + Embedding)</el-divider>

    <el-form-item label="向量检索引擎">
      <el-select
        :model-value="modelValue.driver"
        style="width: 100%"
        @update:model-value="updateField('driver', $event)"
      >
        <el-option label="关闭（仅本地关键词与规则权重检索）" value="none" />
        <el-option label="Qdrant 外部向量库（语义混合检索 + 近似去重）" value="qdrant" />
      </el-select>
    </el-form-item>

    <template v-if="modelValue.driver === 'qdrant'">
      <el-form-item label="Qdrant 地址">
        <el-input
          :model-value="modelValue.endpoint"
          placeholder="例如 http://qdrant:6333 或 http://127.0.0.1:6333"
          @update:model-value="updateField('endpoint', $event)"
        />
      </el-form-item>
      <el-form-item label="Qdrant API Key">
        <el-input
          :model-value="modelValue.api_key"
          type="password"
          show-password
          :placeholder="
            modelValue.has_api_key ? '已配置（留空保持不变，填 __CLEAR__ 清空）' : '可选'
          "
          @update:model-value="updateField('api_key', $event)"
        />
      </el-form-item>
      <el-form-item label="Collection 名称">
        <el-input
          :model-value="modelValue.collection"
          placeholder="minefolio_memories"
          @update:model-value="updateField('collection', $event)"
        />
      </el-form-item>
      <el-form-item label="Embedding 服务商">
        <el-select
          :model-value="modelValue.embedding_provider"
          clearable
          placeholder="复用已配置服务商，或留空使用下方自定义 URL"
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
      <el-form-item label="Embedding Base URL">
        <el-input
          :model-value="modelValue.embedding_base_url"
          placeholder="例如 http://127.0.0.1:11434/v1（留空则继承所选服务商）"
          @update:model-value="updateField('embedding_base_url', $event)"
        />
      </el-form-item>
      <el-form-item label="Embedding API Key">
        <el-input
          :model-value="modelValue.embedding_api_key"
          type="password"
          show-password
          :placeholder="
            modelValue.has_embedding_api_key
              ? '已配置（留空保持不变）'
              : '复用服务商密钥或本地 Ollama 可留空'
          "
          @update:model-value="updateField('embedding_api_key', $event)"
        />
      </el-form-item>
      <el-form-item label="Embedding 模型">
        <el-input
          :model-value="modelValue.embedding_model"
          placeholder="例如 bge-m3（本地）或 text-embedding-3-small（OpenAI）"
          @update:model-value="updateField('embedding_model', $event)"
        />
      </el-form-item>
      <el-form-item label="向量维度">
        <el-input-number
          :model-value="modelValue.embedding_dim"
          :min="0"
          :max="8192"
          :step="128"
          @update:model-value="updateField('embedding_dim', $event ?? 0)"
        />
        <span class="dim-hint">0 表示按首条向量自动探测</span>
      </el-form-item>
      <el-form-item>
        <div class="vec-test-block">
          <div class="vec-test-row">
            <el-button size="small" :loading="testing" @click="runTest"
              >测试向量库与 Embedding 连通性</el-button
            >
            <span v-if="testSummary" class="vec-test-msg" :class="{ 'is-ok': testOk }">
              {{ testSummary }}
            </span>
          </div>
          <div class="vec-privacy-hint">
            隐私保护：当开启「纯比例模式 (ratio_only)」时，系统自动禁止向云端 Embedding
            发送原文，仅允许本地 Ollama / TEI 或自动回退关键词检索。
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
import { encryptText } from '@/utils/crypto'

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
      ? `连通成功（维度 ${res.embedding_dim}，${res.embedding_is_local ? '本地端点' : '云端端点'}）`
      : `Qdrant: ${res.qdrant_ok ? '正常' : res.qdrant_error || '失败'} · Embedding: ${res.embedding_ok ? '正常' : res.embedding_error || '失败'}`
  } catch (err: unknown) {
    testOk.value = false
    testSummary.value = err instanceof Error ? err.message : '连通性测试失败'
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
