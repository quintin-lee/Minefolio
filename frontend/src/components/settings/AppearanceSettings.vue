<template>
  <div class="panel-container">
    <div class="panel-header">
      <h3>{{ $t('settings.theme') }}</h3>
    </div>
    <p class="export-hint">{{ $t('settings.themeHint') }}</p>

    <el-radio-group v-model="theme.mode" size="large" style="margin-bottom: 16px">
      <el-radio value="dark">
        <div class="theme-option">
          <Icon icon="ph:moon-stars" width="20" />
          <span>{{ $t('settings.modeDark') }}</span>
        </div>
      </el-radio>
      <el-radio value="light">
        <div class="theme-option">
          <Icon icon="ph:sun" width="20" />
          <span>{{ $t('settings.modeLight') }}</span>
        </div>
      </el-radio>
      <el-radio value="auto">
        <div class="theme-option">
          <Icon icon="ph:desktop" width="20" />
          <span>{{ $t('settings.modeAuto') }}</span>
        </div>
      </el-radio>
    </el-radio-group>

    <el-form label-width="120px" :label-position="labelPosition" class="premium-form">
      <el-form-item :label="$t('settings.currentTheme')">
        <el-text type="primary">{{
          theme.resolvedTheme === 'dark' ? $t('settings.dark') : $t('settings.light')
        }}</el-text>
      </el-form-item>

      <el-form-item :label="$t('settings.showAmount')">
        <el-switch
          :model-value="displaySettings.showAmount"
          @change="(val) => displaySettings.set(Boolean(val))"
        />
        <span class="hint-text">{{ $t('settings.amountMaskHintLabel') }}</span>
      </el-form-item>

      <el-form-item :label="$t('settings.priceDirection')">
        <el-radio-group
          :model-value="displaySettings.priceDirection"
          @change="(val) => displaySettings.setPriceDirection(val as PriceDirection)"
        >
          <el-radio-button value="red-up">{{ $t('settings.priceDirectionRedUp') }}</el-radio-button>
          <el-radio-button value="green-up">{{
            $t('settings.priceDirectionGreenUp')
          }}</el-radio-button>
        </el-radio-group>
        <span class="hint-text">{{ $t('settings.priceDirectionHint') }}</span>
      </el-form-item>

      <el-form-item :label="$t('settings.language')">
        <el-radio-group :model-value="locale" @change="(val) => setLocale(val as AppLocale)">
          <el-radio-button value="zh-CN">{{ $t('settings.languageZhCN') }}</el-radio-button>
          <el-radio-button value="en-US">{{ $t('settings.languageEnUS') }}</el-radio-button>
        </el-radio-group>
      </el-form-item>
    </el-form>
  </div>
</template>

<script setup lang="ts">
import { watch } from 'vue'
import { Icon } from '@iconify/vue'
import { useThemeStore } from '@/stores/theme'
import { useDisplaySettingsStore, type PriceDirection } from '@/stores/display-settings'
import { useResponsiveFormLabel } from '@/composables/useResponsiveFormLabel'
import { useI18n, type AppLocale } from '@/composables/useI18n'

const { labelPosition } = useResponsiveFormLabel()
const { locale, setLocale } = useI18n()

const theme = useThemeStore()
const displaySettings = useDisplaySettingsStore()

watch(
  () => theme.mode,
  (newMode) => {
    theme.setMode(newMode)
  },
)
</script>

<style scoped>
.theme-option {
  display: flex;
  align-items: center;
  gap: 8px;
}

:deep(.el-radio__label) {
  display: flex !important;
  align-items: center !important;
  padding-left: 8px !important;
  font-size: 14px !important;
}

.hint-text {
  margin-left: 8px;
  font-size: 12px;
  color: var(--mf-text-muted);
}
</style>
