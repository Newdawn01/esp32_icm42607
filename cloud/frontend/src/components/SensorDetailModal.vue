<template>
  <el-dialog
    :model-value="modelValue"
    @update:model-value="v => emit('update:modelValue', v)"
    @opened="onDialogOpened"
    width="900px"
    :close-on-click-modal="false"
    class="sensor-detail-dialog"
    destroy-on-close
  >
    <template #header v-if="sensor">
      <div class="detail-header">
        <div>
          <h3 class="detail-title">
            <span class="font-mono">{{ sensor.id }}</span>
            <el-tag :type="statusType(sensor.status)" size="small" style="margin-left:8px">
              {{ statusLabel(sensor.status) }}
            </el-tag>
          </h3>
          <div class="detail-subtitle">{{ getSensorName(sensor) }} · {{ getSensorLoc(sensor) }}</div>
        </div>
      </div>
    </template>

    <div v-if="sensor" class="detail-body">
      <!-- Tabs -->
      <el-tabs v-model="activeTab" class="detail-tabs">
        <!-- Overview tab -->
        <el-tab-pane :label="t('overview')" name="overview">
          <div class="tab-content">
            <!-- Gauges row -->
            <div class="gauges-row">
              <div class="gauge-item">
                <GaugeMeter
                  ref="gauge1Ref"
                  :value="Number.isFinite(sensor.rms) ? sensor.rms : 0"
                  :max="20"
                  :warn="isoWarn"
                  :crit="isoCrit"
                  :title="t('gauge_velocity')"
                />
                <div class="gauge-unit">mm/s</div>
              </div>
              <div class="gauge-item">
                <GaugeMeter
                  ref="gauge2Ref"
                  :value="Number.isFinite(sensor.rms) ? sensor.rms * 2.5 : 0"
                  :max="50"
                  :warn="isoWarn * 2.5"
                  :crit="isoCrit * 2.5"
                  :title="t('gauge_accel')"
                />
                <div class="gauge-unit">mm/s²</div>
              </div>
              <div class="gauge-item">
                <GaugeMeter
                  ref="gauge3Ref"
                  :value="Number.isFinite(sensor.peak) ? sensor.peak * 0.3 : 0"
                  :max="200"
                  :warn="100"
                  :crit="180"
                  :title="t('gauge_disp')"
                />
                <div class="gauge-unit">μm</div>
              </div>
            </div>

            <!-- ISO compliance bar -->
            <div class="iso-section">
              <div class="section-label">{{ t('detail_iso') }}</div>
              <el-form inline size="small" class="iso-form">
                <el-form-item :label="t('iso_class')">
                  <el-select v-model="isoClass" style="width:240px" @change="onIsoChange">
                    <el-option :label="t('iso_class_i')" value="I" />
                    <el-option :label="t('iso_class_ii')" value="II" />
                    <el-option :label="t('iso_class_iii')" value="III" />
                    <el-option :label="t('iso_class_iv')" value="IV" />
                  </el-select>
                </el-form-item>
              </el-form>
              <div class="iso-bar-wrapper">
                <div class="iso-bar">
                  <div class="iso-zone good" :style="{width: isoGoodPct + '%'}">{{ t('iso_good') }}</div>
                  <div class="iso-zone sat" :style="{width: isoSatPct + '%'}">{{ t('iso_satisfactory') }}</div>
                  <div class="iso-zone unsat" :style="{width: isoUnsatPct + '%'}">{{ t('iso_unsatisfactory') }}</div>
                  <div class="iso-zone danger">{{ t('iso_danger') }}</div>
                </div>
                <div class="iso-marker" :style="{left: isoMarkerPct + '%'}" :class="isoMarkerClass">
                  <div class="iso-marker-line"></div>
                  <div class="iso-marker-val">{{ (sensor.rms ?? 0).toFixed(1) }}</div>
                </div>
              </div>
              <div class="iso-labels">
                <span>0</span>
                <span>{{ isoWarn.toFixed(1) }}</span>
                <span>{{ isoCrit.toFixed(1) }}</span>
                <span>{{ (isoCrit*1.8).toFixed(1) }} mm/s</span>
              </div>
            </div>

            <!-- Waveform (三轴) -->
            <div class="chart-section">
              <div class="chart-section-header">
                <div class="section-label">{{ t('waveform') }}</div>
                <AxisSelector v-model="selectedAxis" />
              </div>
              <WaveformChart
                ref="waveformRef"
                v-if="waveform"
                :points="waveform.points"
                :axes="waveform.axes"
                :selected-axis="selectedAxis"
                :status="sensor.status"
                :sample-rate="waveform.sampleRate"
                height="180px"
              />
            </div>

            <!-- FFT -->
            <div class="chart-section">
              <div class="section-label">{{ t('fft_spectrum') }}</div>
              <FFTChart ref="fftRef" v-if="fftData" :fft-data="fftData" :selected-axis="selectedAxis" height="220px" />
            </div>

            <!-- Trend -->
            <div class="chart-section">
              <div class="section-label">{{ t('detail_history') }}</div>
              <div class="range-btns">
                <el-radio-group v-model="trendRange" size="small" @change="loadHistory">
                  <el-radio-button v-for="r in trendRanges" :key="r.v" :value="r.v">{{ r.l }}</el-radio-button>
                </el-radio-group>
              </div>
              <TrendChart ref="trendRef" v-if="history" :points="history.points" height="200px" />
            </div>

            <!-- Fault diagnosis -->
            <div v-if="fftData?.peaks?.length" class="diagnosis-section">
              <div class="section-label">{{ t('diagnosis_title') }}</div>
              <div class="diagnosis-list">
                <div v-for="(p, i) in fftData.peaks" :key="i" class="diagnosis-item">
                  <el-icon color="#ef4444"><WarningFilled /></el-icon>
                  <div>
                    <strong>{{ (p.freq ?? 0).toFixed(1) }} Hz</strong> ({{ (p.amp ?? 0).toFixed(1) }} mm/s) —
                    {{ p.cause?.[lang] || p.cause?.en }}
                  </div>
                </div>
              </div>
            </div>
          </div>
        </el-tab-pane>

        <!-- Config tab -->
        <el-tab-pane :label="t('detail_config')" name="config">
          <div class="tab-content">
            <el-form :model="configForm" label-width="180px" size="default">
              <el-divider content-position="left">{{ t('config_acquisition') }}</el-divider>
              <el-form-item :label="t('config_odr')">
                <el-select v-model="configForm.odr" style="width:200px">
                  <el-option v-for="v in [12.5,25,50,100,200,400,800,1600]" :key="v" :label="v + ' Hz'" :value="v" />
                </el-select>
              </el-form-item>
              <el-form-item :label="t('config_range')">
                <el-select v-model="configForm.range" style="width:200px">
                  <el-option v-for="v in [2,4,8,16]" :key="v" :label="v + ' g'" :value="v" />
                </el-select>
              </el-form-item>
              <el-form-item :label="t('config_acquire_ms')">
                <el-input-number v-model="configForm.acquireMs" :min="500" :max="5000" :step="100" />
              </el-form-item>
              <el-form-item :label="t('config_interval_ms')">
                <el-input-number v-model="configForm.intervalMs" :min="60000" :max="86400000" :step="60000" />
              </el-form-item>

              <el-divider content-position="left">{{ t('config_thresholds') }}</el-divider>
              <el-form-item :label="t('config_rms_warn')">
                <el-input-number v-model="configForm.rmsWarn" :min="0.1" :max="20" :step="0.1" />
              </el-form-item>
              <el-form-item :label="t('config_rms_crit')">
                <el-input-number v-model="configForm.rmsCrit" :min="0.1" :max="50" :step="0.1" />
              </el-form-item>
              <el-form-item :label="t('config_peak_warn')">
                <el-input-number v-model="configForm.peakWarn" :min="0.1" :max="30" :step="0.5" />
              </el-form-item>
              <el-form-item :label="t('config_peak_crit')">
                <el-input-number v-model="configForm.peakCrit" :min="0.1" :max="60" :step="0.5" />
              </el-form-item>
              <el-form-item :label="t('config_temp_warn')">
                <el-input-number v-model="configForm.tempWarn" :min="20" :max="100" />
              </el-form-item>
              <el-form-item :label="t('config_temp_crit')">
                <el-input-number v-model="configForm.tempCrit" :min="20" :max="150" />
              </el-form-item>

              <el-form-item>
                <el-button type="primary" @click="saveConfig" :loading="savingConfig">
                  {{ t('config_save') }}
                </el-button>
              </el-form-item>
            </el-form>
          </div>
        </el-tab-pane>

        <!-- Commands tab -->
        <el-tab-pane :label="t('detail_actions')" name="commands">
          <div class="tab-content commands-grid">
            <div class="cmd-card" @click="sendCmd('acquire_now')">
              <el-icon :size="28" color="#2563eb"><VideoPlay /></el-icon>
              <div class="cmd-name">{{ t('cmd_acquire') }}</div>
              <div class="cmd-desc">{{ t('cmd_acquire_desc') }}</div>
            </div>
            <div class="cmd-card" @click="sendCmd('reboot')">
              <el-icon :size="28" color="#f59e0b"><RefreshRight /></el-icon>
              <div class="cmd-name">{{ t('cmd_reboot') }}</div>
              <div class="cmd-desc">{{ t('cmd_reboot_desc') }}</div>
            </div>
            <div class="cmd-card" @click="sendCmd('self_test')">
              <el-icon :size="28" color="#22c55e"><CircleCheck /></el-icon>
              <div class="cmd-name">{{ t('cmd_selftest') }}</div>
              <div class="cmd-desc">{{ t('cmd_selftest_desc') }}</div>
            </div>
          </div>
        </el-tab-pane>

        <!-- OTA tab -->
        <el-tab-pane :label="t('detail_ota')" name="ota">
          <div class="tab-content">
            <el-descriptions :column="2" border size="small" class="mb-4">
              <el-descriptions-item :label="t('ota_current')">{{ sensor.firmware }}</el-descriptions-item>
              <el-descriptions-item :label="t('detail_model')">{{ sensor.model }}</el-descriptions-item>
            </el-descriptions>

            <el-form label-width="140px" size="default">
              <el-form-item :label="t('ota_select')">
                <el-select v-model="otaVersion" :placeholder="t('ota_select_version')" style="width:240px">
                  <el-option label="v2.4.0" value="v2.4.0" />
                  <el-option label="v2.4.1 (current)" value="v2.4.1" disabled />
                  <el-option label="v2.5.0-beta" value="v2.5.0-beta" />
                </el-select>
              </el-form-item>
              <el-form-item :label="t('ota_upload')">
                <el-upload
                  :auto-upload="false"
                  :show-file-list="true"
                  accept=".bin"
                  :limit="1"
                >
                  <el-button><el-icon><Upload /></el-icon> {{ t('select_file') }}</el-button>
                </el-upload>
              </el-form-item>
              <el-form-item>
                <el-button type="warning" @click="startOTA" :loading="otaInProgress">
                  <el-icon><Download /></el-icon> {{ t('ota_start') }}
                </el-button>
              </el-form-item>
            </el-form>

            <!-- OTA Progress -->
            <div v-if="otaInProgress" class="ota-progress">
              <div class="ota-status-label">{{ otaStatusLabel }}</div>
              <el-progress :percentage="otaProgress" :status="otaFailed ? 'exception' : otaProgress>=100?'success':''" />
            </div>

            <el-divider>{{ t('ota_history') }}</el-divider>
            <el-table :data="otaHistory" size="small">
              <el-table-column prop="version" :label="t('col_version')" />
              <el-table-column prop="date" :label="t('col_date')" />
              <el-table-column prop="status" :label="t('col_status')">
                <template #default="{row}">
                  <el-tag :type="row.status==='success'?'success':'danger'" size="small">
                    {{ row.status === 'success' ? t('status_success') : t('status_failed') }}
                  </el-tag>
                </template>
              </el-table-column>
            </el-table>
          </div>
        </el-tab-pane>
      </el-tabs>
    </div>
  </el-dialog>
</template>

<script setup>
import { ref, computed, watch, onUnmounted, nextTick } from 'vue'
import { ElMessage, ElMessageBox } from 'element-plus'
import { WarningFilled, VideoPlay, RefreshRight, CircleCheck, Upload, Download } from '@element-plus/icons-vue'
import { useSettingsStore } from '@/stores/settings'
import { useSensorStore } from '@/stores/sensors'
import { useI18n } from '@/utils/i18n'
import { getWaveformApi, getFFTApi, getHistoryApi, saveConfigApi, sendCommandApi, startOTAApi } from '@/api'
import { ISO_CLASSES } from '@/utils/mock'
import WaveformChart from '@/components/WaveformChart.vue'
import FFTChart from '@/components/FFTChart.vue'
import AxisSelector from '@/components/AxisSelector.vue'
import TrendChart from '@/components/TrendChart.vue'
import GaugeMeter from '@/components/GaugeMeter.vue'

const props = defineProps({
  modelValue: Boolean,
  sensor: Object
})
const emit = defineEmits(['update:modelValue'])

const { t } = useI18n()
const settingsStore = useSettingsStore()
const sensorStore = useSensorStore()
const lang = computed(() => settingsStore.lang)

const activeTab = ref('overview')
const waveform = ref(null)
const fftData = ref(null)
const history = ref(null)
const selectedAxis = ref('all')
const trendRange = ref('7d')
const trendRanges = computed(() => [
  { v: '24h', l: t('time_24h') }, { v: '7d', l: t('time_7d') }, { v: '30d', l: t('time_30d') }
])

// ISO class
const isoClass = ref('II')
const isoWarn = computed(() => ISO_CLASSES[isoClass.value]?.warn || 2.8)
const isoCrit = computed(() => ISO_CLASSES[isoClass.value]?.crit || 7.1)
const isoScale = computed(() => isoCrit.value * 1.8)
const isoGoodPct = computed(() => (isoWarn.value / isoScale.value) * 100)
const isoSatPct = computed(() => ((isoCrit.value - isoWarn.value) / isoScale.value) * 100)
const isoUnsatPct = computed(() => ((isoCrit.value * 1.4 - isoCrit.value) / isoScale.value) * 100)
const isoMarkerPct = computed(() => Math.min(98, (props.sensor?.rms / isoScale.value) * 100))
const isoMarkerClass = computed(() => {
  if (!props.sensor) return ''
  if (props.sensor.rms >= isoCrit.value) return 'danger'
  if (props.sensor.rms >= isoWarn.value) return 'warning'
  return 'good'
})
function onIsoChange() {
  // ISO class selection updates the gauge thresholds and bar display
}

// Config form - defaults
const configForm = ref({
  odr: 100, range: 4, acquireMs: 2000, intervalMs: 600000,
  rmsWarn: 5.0, rmsCrit: 8.0, peakWarn: 12.0, peakCrit: 20.0,
  tempWarn: 55, tempCrit: 70
})
const savingConfig = ref(false)

// OTA
const otaVersion = ref('')
const otaInProgress = ref(false)
const otaProgress = ref(0)
const otaFailed = ref(false)
const otaStatusLabel = ref('')
const otaHistory = [
  { version: 'v2.4.1', date: '2025-06-15', status: 'success' },
  { version: 'v2.4.0', date: '2025-05-20', status: 'success' },
  { version: 'v2.3.8', date: '2025-04-10', status: 'success' }
]
let otaTimer = null
let otaTimeout = null

// 图表 refs，用于 dialog 打开后 resize
const gauge1Ref = ref(null)
const gauge2Ref = ref(null)
const gauge3Ref = ref(null)
const waveformRef = ref(null)
const fftRef = ref(null)
const trendRef = ref(null)

function onDialogOpened() {
  // dialog 打开动画完成后，强制 resize 所有图表（解决挤压 bug）
  nextTick(() => {
    setTimeout(() => {
      gauge1Ref.value?.resize?.()
      gauge2Ref.value?.resize?.()
      gauge3Ref.value?.resize?.()
      waveformRef.value?.resize?.()
      fftRef.value?.resize?.()
      trendRef.value?.resize?.()
    }, 100)
  })
}

function getSensorName(s) { return s?.name?.[lang.value] || s?.name?.en || '' }
function getSensorLoc(s) { return s?.loc?.[lang.value] || s?.loc?.en || '' }
function statusLabel(s) { return { normal: t('s_normal'), warning: t('s_warning'), critical: t('s_critical'), offline: t('s_offline') }[s] }
function statusType(s) { return { normal: 'success', warning: 'warning', critical: 'danger', offline: 'info' }[s] || 'info' }

async function loadDetailData() {
  if (!props.sensor) return
  try {
    // 历史数据通过API获取，波形/FFT通过Socket.IO实时接收
    const h = await getHistoryApi(props.sensor.id, trendRange.value)
    history.value = h
  } catch(e) {
    console.error('Failed to load sensor detail:', e)
  }
  // 波形和FFT从store获取实时数据（Socket.IO推送）
  waveform.value = sensorStore.waveform
  fftData.value = sensorStore.fftData
  // Load config from sensor if available
  if (props.sensor.config) {
    configForm.value = { ...configForm.value, ...props.sensor.config }
  }
  // Set ISO class from sensor data
  if (props.sensor.isoClass && ISO_CLASSES[props.sensor.isoClass]) {
    isoClass.value = props.sensor.isoClass
  }
}

// 监听 store 中波形/FFT 变化，Socket.IO 推送新数据时自动更新显示
watch(() => sensorStore.waveform, (newVal) => {
  if (newVal && newVal.sensorId === props.sensor?.id) {
    waveform.value = newVal
  }
})
watch(() => sensorStore.fftData, (newVal) => {
  if (newVal && newVal.sensorId === props.sensor?.id) {
    fftData.value = newVal
  }
})

async function loadHistory() {
  if (!props.sensor) return
  try {
    history.value = await getHistoryApi(props.sensor.id, trendRange.value)
  } catch(e) {
    console.error('Failed to load history:', e)
  }
}

async function saveConfig() {
  savingConfig.value = true
  try {
    await saveConfigApi(props.sensor.id, configForm.value)
    ElMessage.success(t('config_saved'))
  } catch(e) {
    ElMessage.error(t('cmd_failed'))
  } finally {
    savingConfig.value = false
  }
}

async function sendCmd(cmd) {
  const labels = {
    acquire_now: t('cmd_acquire'),
    reboot: t('cmd_reboot'),
    self_test: t('cmd_selftest')
  }
  try {
    await ElMessageBox.confirm(
      t('cmd_confirm', { cmd: labels[cmd] }),
      t('cmd_confirm_title'),
      { type: 'warning', confirmButtonText: t('confirm'), cancelButtonText: t('cancel') }
    )
    await sendCommandApi(props.sensor.id, cmd)
    ElMessage.success(t('cmd_sent'))
  } catch(e) {
    if (e !== 'cancel') ElMessage.error(t('cmd_failed'))
  }
}

async function startOTA() {
  if (!otaVersion.value) {
    ElMessage.warning(t('ota_select_version'))
    return
  }
  try {
    await ElMessageBox.confirm(
      t('ota_confirm', { version: otaVersion.value }),
      t('ota_title_confirm'),
      { type: 'warning', confirmButtonText: t('confirm'), cancelButtonText: t('cancel') }
    )
    const result = await startOTAApi(props.sensor.id, otaVersion.value)
    if (!result?.success) throw new Error(result?.error || 'OTA request was rejected')
    otaInProgress.value = true
    otaFailed.value = false
    otaProgress.value = 0
    otaStatusLabel.value = t('ota_waiting')
  } catch(e) {
    if (e !== 'cancel') ElMessage.error(t('cmd_failed'))
  }
}

function cleanupOTATimers() {
  if (otaTimer) {
    clearInterval(otaTimer)
    otaTimer = null
  }
  if (otaTimeout) {
    clearTimeout(otaTimeout)
    otaTimeout = null
  }
}

watch(() => props.modelValue, (val) => {
  if (val && props.sensor) {
    loadDetailData()
    activeTab.value = 'overview'
  } else {
    // Cleanup when dialog closes
    cleanupOTATimers()
    otaInProgress.value = false
  }
})

onUnmounted(() => {
  cleanupOTATimers()
})
</script>

<style scoped>
.detail-header { padding: 0; }
.detail-title { font-size: 18px; font-weight: 700; margin: 0; display: flex; align-items: center; }
.detail-subtitle { font-size: 13px; color: #64748b; margin-top: 4px; }

.detail-body { max-height: 70vh; overflow-y: auto; }
.detail-tabs :deep(.el-tabs__header) { margin-bottom: 16px; }
.tab-content { padding: 4px 0; }

/* Gauges */
.gauges-row {
  display: grid;
  grid-template-columns: repeat(3, 1fr);
  gap: 16px;
  margin-bottom: 24px;
}
.gauge-item {
  text-align: center;
  background: #f8fafc;
  border-radius: 10px;
  padding: 8px;
}
.gauge-unit { font-size: 11px; color: #94a3b8; margin-top: -8px; }

/* ISO bar */
.iso-section { margin-bottom: 24px; }
.section-label {
  font-size: 12px;
  font-weight: 600;
  color: #64748b;
  text-transform: uppercase;
  letter-spacing: 0.05em;
  margin-bottom: 10px;
}
.iso-form { margin-bottom: 8px; }
.iso-bar-wrapper { position: relative; height: 28px; margin: 16px 0 4px; }
.iso-bar {
  display: flex;
  height: 20px;
  border-radius: 4px;
  overflow: hidden;
}
.iso-zone {
  display: flex;
  align-items: center;
  justify-content: center;
  font-size: 10px;
  font-weight: 600;
  color: #fff;
}
.iso-zone.good { background: #22c55e; }
.iso-zone.sat { background: #84cc16; }
.iso-zone.unsat { background: #f59e0b; }
.iso-zone.danger { background: #ef4444; flex: 1; }
.iso-marker {
  position: absolute;
  top: -4px;
  transform: translateX(-50%);
}
.iso-marker-line {
  width: 2px;
  height: 28px;
  background: #0f172a;
  margin: 0 auto;
}
.iso-marker-val {
  font-size: 11px;
  font-weight: 700;
  color: #0f172a;
  white-space: nowrap;
  text-align: center;
}
.iso-labels {
  display: flex;
  justify-content: space-between;
  font-size: 10px;
  color: #94a3b8;
}

.chart-section { margin-bottom: 24px; }
.chart-section-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  margin-bottom: 10px;
}
.chart-section-header .section-label { margin-bottom: 0; }
.range-btns { margin-bottom: 8px; }

/* Diagnosis */
.diagnosis-section { margin-bottom: 16px; }
.diagnosis-list { display: flex; flex-direction: column; gap: 8px; }
.diagnosis-item {
  display: flex;
  align-items: flex-start;
  gap: 8px;
  padding: 10px 12px;
  background: #fef2f2;
  border-radius: 8px;
  font-size: 13px;
  color: #991b1b;
}

/* Commands */
.commands-grid {
  display: grid;
  grid-template-columns: repeat(3, 1fr);
  gap: 16px;
}
.cmd-card {
  background: #f8fafc;
  border: 1px solid #e2e8f0;
  border-radius: 12px;
  padding: 24px;
  text-align: center;
  cursor: pointer;
  transition: all 0.15s;
}
.cmd-card:hover {
  border-color: #2563eb;
  background: #eff6ff;
  transform: translateY(-2px);
  box-shadow: 0 4px 12px rgba(37,99,235,0.15);
}
.cmd-name { font-weight: 600; margin-top: 8px; color: #0f172a; }
.cmd-desc { font-size: 12px; color: #94a3b8; margin-top: 4px; }

/* OTA */
.ota-progress { margin: 20px 0; padding: 16px; background: #f8fafc; border-radius: 8px; }
.ota-status-label { font-size: 13px; font-weight: 600; margin-bottom: 8px; color: #475569; }
.mb-4 { margin-bottom: 16px; }
</style>
