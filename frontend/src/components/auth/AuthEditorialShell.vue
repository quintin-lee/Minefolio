<template>
  <div class="login-container">
    <div class="login-ambient" aria-hidden="true" />
    <div class="login-grid" aria-hidden="true" />
    <div class="login-page-frame" aria-hidden="true" />

    <header class="login-masthead">
      <div class="masthead-brand">
        <AppLogo :size="20" :animated="false" />
        <span class="masthead-name">MINEFOLIO</span>
        <span class="masthead-divider" aria-hidden="true" />
        <span class="masthead-tag">{{ t('login.editorialTag') }}</span>
      </div>
      <ThemeToggle />
    </header>

    <main class="auth-shell">
      <div class="auth-frame mf-animate-in">
        <span
          v-for="pos in ['tl', 'tr', 'bl', 'br']"
          :key="pos"
          :class="['frame-corner', pos]"
          aria-hidden="true"
        />
        <slot />
      </div>
    </main>

    <footer class="login-footer">
      <span>{{ t('login.footerEdition') }}</span>
      <span class="footer-security">
        <span class="security-dot" aria-hidden="true" />
        {{ t('login.footerSecurity') }}
      </span>
    </footer>
  </div>
</template>

<script setup lang="ts">
import { t } from '@/utils/locale'
import AppLogo from '@/components/AppLogo.vue'
import ThemeToggle from '@/components/ThemeToggle.vue'
</script>

<style scoped>
.login-container {
  min-height: 100vh;
  min-height: 100dvh;
  display: flex;
  flex-direction: column;
  justify-content: space-between;
  align-items: center;
  padding: 20px 24px;
  box-sizing: border-box;
  position: relative;
  overflow: hidden;
  background-color: var(--mf-background);
}

.login-ambient,
.login-grid,
.login-page-frame {
  position: absolute;
  pointer-events: none;
}

.login-ambient,
.login-grid {
  inset: 0;
}

.login-ambient {
  --mf-ambient-top: 0.12;
  --mf-ambient-corner: 0.08;
  background:
    radial-gradient(
      ellipse 65% 45% at 50% -8%,
      rgba(var(--mf-primary-rgb), var(--mf-ambient-top)) 0%,
      transparent 70%
    ),
    radial-gradient(
      circle at 88% 86%,
      rgba(var(--mf-accent-rgb), var(--mf-ambient-corner)) 0%,
      transparent 50%
    );
}

.login-grid {
  --mf-grid-alpha: 0.055;
  background-image:
    linear-gradient(
      to right,
      rgba(var(--mf-primary-rgb), var(--mf-grid-alpha)) 1px,
      transparent 1px
    ),
    linear-gradient(
      to bottom,
      rgba(var(--mf-primary-rgb), var(--mf-grid-alpha)) 1px,
      transparent 1px
    );
  background-size: 64px 64px;
  mask-image: radial-gradient(ellipse 74% 66% at 50% 48%, #000 18%, transparent 82%);
  -webkit-mask-image: radial-gradient(ellipse 74% 66% at 50% 48%, #000 18%, transparent 82%);
}

:global([data-theme='light']) .login-ambient,
:global(html.light) .login-ambient {
  --mf-ambient-top: 0.08;
  --mf-ambient-corner: 0.05;
}

:global([data-theme='light']) .login-grid,
:global(html.light) .login-grid {
  --mf-grid-alpha: 0.07;
}

.login-page-frame {
  inset: 18px;
  border: 1px solid var(--mf-border-subtle);
  border-radius: 6px;
}

.login-masthead,
.login-footer {
  width: 100%;
  max-width: 1120px;
  z-index: 5;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 6px 12px;
  box-sizing: border-box;
}

.masthead-brand {
  display: flex;
  align-items: center;
  gap: 10px;
  min-width: 0;
}

.masthead-name {
  font-family: var(--mf-font-mono);
  font-size: 11.5px;
  font-weight: 600;
  letter-spacing: 0.18em;
  color: var(--mf-text-main);
}

.masthead-divider {
  width: 1px;
  height: 12px;
  background: var(--mf-border);
}

.masthead-tag {
  font-family: var(--mf-font-mono);
  font-size: 10.5px;
  letter-spacing: 0.14em;
  text-transform: uppercase;
  color: var(--mf-text-muted);
}

.auth-shell {
  flex: 1;
  display: flex;
  align-items: center;
  justify-content: center;
  width: 100%;
  padding: 24px 0;
  position: relative;
  z-index: 2;
}

.auth-frame {
  position: relative;
  padding: 10px;
  border-radius: calc(var(--mf-radius-xl) + 8px);
  border: 1px solid var(--mf-border-subtle);
  background: rgba(var(--mf-primary-rgb), 0.024);
}

.frame-corner {
  position: absolute;
  width: 12px;
  height: 12px;
  pointer-events: none;
  border: 0 solid rgba(var(--mf-primary-rgb), 0.48);
}

.frame-corner.tl,
.frame-corner.tr {
  top: -1px;
  border-top-width: 1px;
}

.frame-corner.bl,
.frame-corner.br {
  bottom: -1px;
  border-bottom-width: 1px;
}

.frame-corner.tl,
.frame-corner.bl {
  left: -1px;
  border-left-width: 1px;
}

.frame-corner.tr,
.frame-corner.br {
  right: -1px;
  border-right-width: 1px;
}

.frame-corner.tl {
  border-top-left-radius: 6px;
}

.frame-corner.tr {
  border-top-right-radius: 6px;
}

.frame-corner.bl {
  border-bottom-left-radius: 6px;
}

.frame-corner.br {
  border-bottom-right-radius: 6px;
}

.login-footer {
  font-family: var(--mf-font-mono);
  font-size: 11px;
  letter-spacing: 0.08em;
  text-transform: uppercase;
  color: var(--mf-text-muted);
}

.footer-security {
  display: inline-flex;
  align-items: center;
  gap: 8px;
}

.security-dot {
  width: 6px;
  height: 6px;
  border-radius: 50%;
  background: var(--mf-primary);
  opacity: 0.85;
}

@media (max-width: 640px) {
  .login-container {
    padding: 14px 16px;
  }

  .login-page-frame,
  .masthead-divider,
  .masthead-tag,
  .frame-corner {
    display: none;
  }

  .login-masthead,
  .login-footer {
    padding: 4px 0;
  }

  .auth-shell {
    padding: 16px 0;
  }

  .auth-frame {
    padding: 0;
    border-color: transparent;
    background: transparent;
  }

  .login-footer {
    flex-direction: column;
    text-align: center;
    gap: 4px;
    font-size: 10px;
  }
}
</style>
