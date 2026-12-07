<template>
  <div class="tag-picker">
    <div class="tag-picker__selected">
      <el-tag
        v-for="t in model"
        :key="t.id || t.name"
        :color="t.color || '#c8a46b'"
        closable
        size="small"
        effect="dark"
        class="premium-tag"
        @close="removeTag(t)"
      >
        {{ t.name }}
      </el-tag>
      <span v-if="model.length === 0" class="tag-picker__empty">未添加标签</span>
    </div>

    <div class="tag-picker__input-wrapper">
      <el-input
        v-model="input"
        placeholder="输入标签名后回车添加"
        :size="size"
        class="premium-input"
        @keydown.enter.prevent="addTag"
        @focus="loadTags()"
      >
        <template #append>
          <el-button class="add-btn" @click="addTag">添加</el-button>
        </template>
      </el-input>
    </div>

    <div v-if="filteredSuggestions.length" class="tag-picker__suggestions">
      <div
        v-for="s in filteredSuggestions"
        :key="s.id"
        class="suggestion-item"
        :class="{ 'is-selected': isSelected(s) }"
        @click="toggleSuggestion(s)"
      >
        <span class="suggestion-dot" :style="{ backgroundColor: s.color || '#cbd5e1' }"></span>
        {{ s.name }}
      </div>
    </div>
  </div>
</template>

<script setup lang="ts">
import { ref, computed, onMounted } from 'vue'
import { tagsApi } from '@/api/tags'
import { fetchAllPages } from '@/utils/pagination'
import { query, rowsFrom } from '@/db/local'

export interface PickedTag {
  id: number
  name: string
  color?: string
}

withDefaults(defineProps<{ size?: 'small' | 'default' }>(), {
  size: 'small',
})

const model = defineModel<PickedTag[]>({ default: () => [] })

const input = ref('')
const allTags = ref<PickedTag[]>([])

function mapTags(rows: unknown[]): PickedTag[] {
  return rows
    .filter((t): t is { id?: unknown; name: string; color?: unknown } =>
      Boolean(
        t &&
        typeof t === 'object' &&
        typeof (t as { name?: unknown }).name === 'string' &&
        (t as { name: string }).name.trim().length > 0,
      ),
    )
    .map((t) => ({
      id: Number(t.id),
      name: t.name.trim(),
      color: t.color ? String(t.color) : undefined,
    }))
}

async function loadTags() {
  try {
    if (typeof tagsApi.list === 'function') {
      const list = await fetchAllPages((page, page_size) => tagsApi.list({ page, page_size }))
      allTags.value = mapTags(list)
      return
    }
  } catch {
    // fallback to local sqlite or suggestions below
  }

  try {
    const res = query('SELECT id, name, color FROM tags WHERE __deleted = 0 ORDER BY id')
    const local = mapTags(rowsFrom(res))
    if (local.length > 0) {
      allTags.value = local
      return
    }
  } catch {
    // localDb not initialized on desktop or unavailable
  }

  try {
    if (typeof tagsApi.suggestions === 'function') {
      const res = await tagsApi.suggestions()
      allTags.value = mapTags(Array.isArray(res) ? res : [])
      return
    }
  } catch {
    // ignore
  }

  allTags.value = []
}

const filteredSuggestions = computed(() => {
  const q = input.value.trim().toLowerCase()
  if (!q) return allTags.value
  return allTags.value.filter((t) => t.name.toLowerCase().includes(q))
})

function isSelected(tag: PickedTag): boolean {
  return model.value.some((t) => (tag.id > 0 && t.id === tag.id) || t.name === tag.name)
}

function addTag() {
  const name = input.value.trim()
  if (!name) return
  if (!model.value.some((t) => t.name === name)) {
    const existing = allTags.value.find((t) => t.name === name)
    if (existing) {
      model.value = [...model.value, existing]
    } else {
      model.value = [...model.value, { id: -Date.now(), name }]
    }
  }
  input.value = ''
}

function toggleSuggestion(s: PickedTag) {
  if (isSelected(s)) {
    model.value = model.value.filter((t) => !((s.id > 0 && t.id === s.id) || t.name === s.name))
  } else {
    model.value = [...model.value, s]
  }
}

function removeTag(tag: PickedTag) {
  model.value = model.value.filter((t) => !(t.id === tag.id && t.name === tag.name))
}

defineExpose({ reload: loadTags })

onMounted(() => loadTags())
</script>

<style scoped>
.tag-picker {
  display: flex;
  flex-direction: column;
  gap: 8px;
  width: 100%;
}

.tag-picker__selected {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  min-height: 24px;
  align-items: center;
}

.premium-tag {
  border: none;
  border-radius: 6px;
  padding: 0 10px;
  font-weight: 500;
  box-shadow: var(--mf-shadow-sm);
}

.tag-picker__empty {
  color: var(--mf-text-muted);
  font-size: 13px;
  font-style: italic;
}

.tag-picker__input-wrapper {
  width: 100%;
  max-width: 300px;
}

@media (max-width: 640px) {
  .tag-picker__input-wrapper {
    max-width: 100%;
  }
}

.premium-input :deep(.el-input-group__append) {
  background-color: var(--mf-primary-light);
  border-left: 0;
}

.add-btn {
  font-weight: 500;
  color: var(--mf-primary);
}

.tag-picker__suggestions {
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
  margin-top: 4px;
  padding: 8px;
  max-height: 160px;
  overflow-y: auto;
  background: var(--mf-surface-muted);
  border-radius: 8px;
  border: 1px dashed var(--mf-primary-border);
}

.suggestion-item {
  cursor: pointer;
  font-size: 12px;
  padding: 4px 10px;
  border-radius: 12px;
  background: var(--mf-surface-hover);
  color: var(--mf-text-muted);
  display: flex;
  align-items: center;
  gap: 6px;
  transition: all 0.2s;
  border: 1px solid var(--mf-primary-light);
}

.suggestion-item:hover,
.suggestion-item.is-selected {
  background: var(--mf-primary-light);
  border-color: var(--mf-primary-border);
  color: var(--mf-text-main);
}

.suggestion-item.is-selected {
  font-weight: 500;
}

.suggestion-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
}
</style>
