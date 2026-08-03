<template>
  <div class="settings-page">
    <el-card shadow="never">
      <template #header>
        <h2>{{ t('settings_title') }}</h2>
      </template>

      <el-form :model="settingsStore" label-width="200px" size="default" style="max-width:700px">
        <el-divider content-position="left">{{ t('set_general') }}</el-divider>
        <el-form-item :label="t('set_language')">
          <el-radio-group v-model="settingsStore.lang" @change="settingsStore.switchLanguage(settingsStore.lang)">
            <el-radio value="zh">中文</el-radio>
            <el-radio value="en">English</el-radio>
          </el-radio-group>
        </el-form-item>

        <el-divider content-position="left">{{ t('set_thresholds') }}</el-divider>
        <el-form-item :label="t('config_rms_warn')">
          <el-input-number v-model="settingsStore.thresholds.rmsWarning" :min="0.1" :max="20" :step="0.1" />
        </el-form-item>
        <el-form-item :label="t('config_rms_crit')">
          <el-input-number v-model="settingsStore.thresholds.rmsCritical" :min="0.1" :max="50" :step="0.1" />
        </el-form-item>
        <el-form-item :label="t('config_peak_warn')">
          <el-input-number v-model="settingsStore.thresholds.peakWarning" :min="0.1" :max="30" :step="0.5" />
        </el-form-item>
        <el-form-item :label="t('config_peak_crit')">
          <el-input-number v-model="settingsStore.thresholds.peakCritical" :min="0.1" :max="60" :step="0.5" />
        </el-form-item>
        <el-form-item :label="t('config_temp_warn')">
          <el-input-number v-model="settingsStore.thresholds.tempWarning" :min="20" :max="100" />
        </el-form-item>
        <el-form-item :label="t('config_temp_crit')">
          <el-input-number v-model="settingsStore.thresholds.tempCritical" :min="20" :max="150" />
        </el-form-item>

        <el-divider content-position="left">{{ t('set_features') }}</el-divider>
        <el-form-item :label="t('feat_rms')">
          <el-switch v-model="settingsStore.features.rms" />
        </el-form-item>
        <el-form-item :label="t('feat_peak')">
          <el-switch v-model="settingsStore.features.peak" />
        </el-form-item>
        <el-form-item :label="t('feat_fft')">
          <el-switch v-model="settingsStore.features.fft" />
        </el-form-item>
        <el-form-item :label="t('feat_kurtosis')">
          <el-switch v-model="settingsStore.features.kurtosis" />
        </el-form-item>

        <el-divider content-position="left">{{ t('set_notifications') }}</el-divider>
        <el-form-item :label="t('set_auto_alert')">
          <el-switch v-model="settingsStore.toggles.autoAlert" />
        </el-form-item>
        <el-form-item :label="t('set_predictive')">
          <el-switch v-model="settingsStore.toggles.predictive" />
        </el-form-item>
        <el-form-item :label="t('set_data_retention')">
          <el-switch v-model="settingsStore.toggles.dataRetention" />
        </el-form-item>
        <el-form-item :label="t('set_quiet_hours')">
          <el-switch v-model="settingsStore.toggles.quietHours" />
        </el-form-item>
        <el-form-item :label="t('set_push_web')">
          <el-switch v-model="settingsStore.toggles.pushWeb" />
        </el-form-item>
        <el-form-item :label="t('set_push_email')">
          <el-switch v-model="settingsStore.toggles.pushEmail" />
        </el-form-item>
        <el-form-item :label="t('set_push_wechat')">
          <el-switch v-model="settingsStore.toggles.pushWechat" />
        </el-form-item>

        <el-form-item>
          <el-button type="primary" @click="handleSave" :loading="saving">{{ t('set_save') }}</el-button>
        </el-form-item>
      </el-form>
    </el-card>
  </div>
</template>

<script setup>
import { ref, onMounted } from 'vue'
import { ElMessage } from 'element-plus'
import { useSettingsStore } from '@/stores/settings'
import { useI18n } from '@/utils/i18n'

const { t } = useI18n()
const settingsStore = useSettingsStore()
const saving = ref(false)

onMounted(() => {
  settingsStore.fetchSettings()
})

async function handleSave() {
  saving.value = true
  try {
    await settingsStore.save()
    ElMessage.success(t('set_save_success'))
  } catch(e) {
    ElMessage.error(t('set_save_failed'))
  } finally {
    saving.value = false
  }
}
</script>

<style scoped>
.settings-page h2 { font-size: 18px; font-weight: 700; margin: 0; }
</style>
