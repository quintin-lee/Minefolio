import js from '@eslint/js'
import tseslint from 'typescript-eslint'
import pluginVue from 'eslint-plugin-vue'
import vueParser from 'vue-eslint-parser'
import eslintConfigPrettier from 'eslint-config-prettier'
import globals from 'globals'

export default [
  {
    ignores: [
      'dist/**',
      'dist-mobile/**',
      'coverage/**',
      'android/**',
      'node_modules/**',
      'node_modules.broken/**',
      'src/db/generated/**',
      'src/auto-imports*.d.ts',
      'src/components*.d.ts',
      'test-results/**',
      'playwright-report/**',
    ],
  },
  js.configs.recommended,
  ...tseslint.configs.recommended,
  ...pluginVue.configs['flat/recommended'],
  {
    files: ['**/*.{ts,tsx,mts,cts,vue}'],
    languageOptions: {
      globals: {
        ...globals.browser,
        __APP_VERSION__: 'readonly',
        __IS_MOBILE__: 'readonly',
      },
    },
    rules: {
      // vue-tsc validates identifiers via auto-imports.d.ts; ESLint no-undef causes false positives
      'no-undef': 'off',
      'vue/multi-word-component-names': 'off',
      'vue/require-default-prop': 'off',
      // 461+ legacy occurrences across frontend/src; kept off while enforcing 0 errors/warnings on all other rules
      '@typescript-eslint/no-explicit-any': 'off',
      '@typescript-eslint/no-unused-vars': [
        'error',
        {
          argsIgnorePattern: '^_',
          varsIgnorePattern: '^_',
          caughtErrorsIgnorePattern: '^_',
        },
      ],
      'no-restricted-syntax': [
        'error',
        {
          selector:
            "CallExpression[callee.property.name='slice'][callee.object.callee.property.name='toISOString']",
          message:
            'Avoid .toISOString().slice(...) for local dates (UTC timezone drift); use localToday() / localThisMonth() from @/utils/format.',
        },
      ],
    },
  },
  {
    files: ['**/*.vue'],
    languageOptions: {
      parser: vueParser,
      parserOptions: {
        parser: tseslint.parser,
        extraFileExtensions: ['.vue'],
        sourceType: 'module',
      },
    },
  },
  {
    files: ['tests/**/*.ts', 'e2e/**/*.ts', '*.config*.ts', 'scripts/**/*.{js,mjs,ts}'],
    languageOptions: {
      globals: {
        ...globals.node,
      },
    },
  },
  {
    files: ['tests/**/*.ts'],
    rules: {
      'vue/one-component-per-file': 'off',
      'vue/require-prop-types': 'off',
    },
  },
  {
    files: [
      'src/api/**/*.ts',
      'src/types/**/*.ts',
      'src/db/**/*.ts',
      'src/stores/**/*.ts',
      'src/sync/**/*.ts',
      'src/utils/**/*.ts',
      'src/composables/**/*.ts',
      'src/views/**/*.vue',
      'src/views-mobile/**/*.vue',
    ],
    rules: {
      '@typescript-eslint/no-explicit-any': 'error',
    },
  },
  eslintConfigPrettier,
]
