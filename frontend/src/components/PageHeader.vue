<template>
  <div
    v-if="hasContent"
    class="mf-page-header page-header"
    :class="{ 'is-compact': compact, 'is-actions-only': isActionsOnly }"
  >
    <div v-if="hasLeft" class="mf-page-header-left" :class="{ 'is-subtitle-only': isSubtitleOnly }">
      <div v-if="title || $slots.extra" class="mf-page-header-heading">
        <div v-if="title" class="header-title">
          <span v-if="icon" class="title-icon-badge" aria-hidden="true">
            <Icon :icon="icon" class="title-icon" />
          </span>
          <div v-else class="title-accent"></div>
          <h1 class="mf-page-title">{{ title }}</h1>
        </div>
        <div v-if="$slots.extra" class="mf-page-header-extra">
          <slot name="extra" />
        </div>
      </div>
      <p v-if="subtitle" class="page-subtitle">{{ subtitle }}</p>
    </div>
    <div v-if="$slots.actions" class="header-actions">
      <slot name="actions" />
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, useSlots } from 'vue'
import { Icon } from '@iconify/vue'

const props = defineProps<{
  title?: string
  subtitle?: string
  icon?: string
  compact?: boolean
}>()

const slots = useSlots()

const hasLeft = computed(() => Boolean(props.title || props.subtitle || slots.extra))
const hasContent = computed(() => Boolean(hasLeft.value || slots.actions))
const isActionsOnly = computed(() => !hasLeft.value && Boolean(slots.actions))
const isSubtitleOnly = computed(() => !props.title && !slots.extra && Boolean(props.subtitle))
</script>

<style scoped>
.mf-page-header {
  display: flex;
  justify-content: space-between;
  align-items: center;
  flex-wrap: wrap;
  gap: 12px 16px;
  flex-shrink: 0;
  margin-bottom: 0;
}

.mf-page-header.is-compact {
  margin-bottom: 0;
}

.mf-page-header.is-actions-only {
  justify-content: flex-end;
}

.mf-page-header-left {
  display: flex;
  flex-direction: column;
  gap: 4px;
  min-width: 0;
  max-width: 760px;
}

.mf-page-header-heading {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 12px 20px;
  min-width: 0;
}

.header-title {
  display: flex;
  align-items: center;
  gap: 10px;
  min-width: 0;
}

.title-accent {
  width: 3px;
  height: 18px;
  background: linear-gradient(180deg, var(--mf-primary) 0%, var(--mf-accent) 100%);
  border-radius: 2px;
  flex-shrink: 0;
}

.title-icon-badge {
  width: 32px;
  height: 32px;
  border-radius: var(--mf-radius-md);
  background: var(--mf-primary-light);
  border: 1px solid var(--mf-primary-border);
  display: inline-flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
}

.title-icon {
  font-size: 18px;
  color: var(--mf-primary);
}

.mf-page-title {
  font-family: var(--mf-font-serif);
  font-size: 24px;
  font-weight: 600;
  color: var(--mf-text-main);
  margin: 0;
  letter-spacing: -0.02em;
  line-height: 1.25;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.mf-page-header-extra {
  display: flex;
  align-items: center;
  min-width: 0;
}

.page-subtitle {
  font-size: 13px;
  color: var(--mf-text-secondary);
  line-height: 1.5;
  margin: 0;
}

.header-actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  margin-left: auto;
}

@media (max-width: 768px) {
  .mf-page-header {
    flex-direction: column;
    align-items: stretch;
    gap: 10px;
  }

  .mf-page-title {
    font-size: 18px;
  }

  .page-subtitle {
    display: none;
  }

  .mf-page-header-left.is-subtitle-only {
    display: none;
  }

  .header-actions {
    width: 100%;
    margin-left: 0;
  }
}
</style>
