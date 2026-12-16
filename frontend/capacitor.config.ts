import type { CapacitorConfig } from '@capacitor/cli'

// Production APK builds default to strict HTTPS without cleartext or mixed content.
// Local LAN HTTP debugging can explicitly opt in with CAP_ALLOW_CLEARTEXT=true or NODE_ENV=development.
const allowCleartextDev =
  process.env.CAP_ALLOW_CLEARTEXT === 'true' || process.env.NODE_ENV === 'development'

const config: CapacitorConfig = {
  appId: 'com.minefolio.app',
  appName: 'Minefolio',
  webDir: 'dist-mobile',
  server: {
    androidScheme: 'https',
    ...(allowCleartextDev ? { cleartext: true } : {}),
  },
  plugins: {
    SplashScreen: {
      launchAutoHide: false,
      backgroundColor: '#0c0b0a',
      showSpinner: false,
      splashFullScreen: false,
      splashImmersive: false,
    },
  },
  android: {
    allowMixedContent: allowCleartextDev,
    backgroundColor: '#0c0b0a',
  },
  ios: {
    backgroundColor: '#0c0b0a',
    contentInset: 'never',
    allowsLinkPreview: false,
  },
}

export default config
