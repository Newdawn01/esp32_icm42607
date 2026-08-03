import { defineStore } from 'pinia'
import { ref } from 'vue'
import { getSettingsApi, saveSettingsApi } from '@/api'
import { setLang, getLang } from '@/utils/i18n'

export const useSettingsStore = defineStore('settings', () => {
  const lang = ref(getLang())
  const thresholds = ref({
    rmsWarning: 5.0, rmsCritical: 8.0,
    peakWarning: 12.0, peakCritical: 20.0,
    tempWarning: 55, tempCritical: 70
  })
  const toggles = ref({
    autoAlert: true, predictive: true, dataRetention: false,
    quietHours: false, pushWeb: true, pushEmail: false, pushWechat: true
  })
  const features = ref({ rms: true, peak: true, fft: true, kurtosis: false })

  function init() {
    fetchSettings()
  }

  async function fetchSettings() {
    try {
      const data = await getSettingsApi()
      thresholds.value = data.thresholds
      toggles.value = data.toggles
      features.value = data.features
    } catch(e) {
      // Use defaults
    }
  }

  async function save() {
    await saveSettingsApi({ thresholds: thresholds.value, toggles: toggles.value, features: features.value })
  }

  function switchLanguage(l) {
    lang.value = l
    setLang(l)
  }

  return { lang, thresholds, toggles, features, init, fetchSettings, save, switchLanguage }
})
