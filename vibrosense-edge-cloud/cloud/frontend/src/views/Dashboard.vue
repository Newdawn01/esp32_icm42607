<template>
  <div class="dashboard">
    <!-- Stats row -->
    <div class="stats-row">
      <div class="stat-card" v-for="stat in statsCards" :key="stat.key">
        <div class="stat-icon" :style="{background: stat.bg}">
          <el-icon :size="22" :color="stat.color"><component :is="stat.icon" /></el-icon>
        </div>
        <div class="stat-info">
          <div class="stat-label">{{ stat.label }}</div>
          <div class="stat-value">{{ stat.value }}</div>
          <div class="stat-trend" :class="stat.trendClass">
            <el-icon v-if="stat.trendIcon"><component :is="stat.trendIcon" :size="12" /></el-icon>
            {{ stat.trend }}
          </div>
        </div>
      </div>
    </div>

    <!-- Main content grid -->
    <div class="main-grid">
      <!-- Left: Sensors list + Alerts -->
      <div class="left-col">
        <!-- Sensors panel -->
        <el-card class="panel" shadow="never">
          <template #header>
            <div class="panel-header">
              <span>{{ t('sensors_title') }} ({{ sensorCountLabel }})</span>
            </div>
          </template>
          <div class="sensor-list">
            <div
              v-for="s in sensorStore.sensors"
              :key="s.id"
              class="sensor-item"
              :class="{ active: s.id === sensorStore.selectedId }"
              @click="selectSensor(s.id)"
            >
              <div class="sensor-indicator" :class="s.status"></div>
              <div class="sensor-info">
                <div class="sensor-name-row">
                  <span class="sensor-id font-mono">{{ s.id }}</span>
                  <span class="sensor-status-dot">
                    <span class="dot" :class="{online: s.online, offline: !s.online}"></span>
                  </span>
                </div>
                <div class="sensor-loc">{{ getSensorName(s) }}</div>
              </div>
              <div class="sensor-metrics">
                <div class="metric-val" :class="s.status">{{ (s.rms ?? 0).toFixed(2) }}</div>
                <div class="metric-unit">mm/s</div>
              </div>
              <div class="sensor-health">
                <el-progress
                  :percentage="s.health"
                  :color="healthColor(s.health)"
                  :stroke-width="4"
                  :show-text="false"
                  style="width:50px"
                />
                <span class="health-pct">{{ s.health }}%</span>
              </div>
            </div>
          </div>
        </el-card>

      </div>

      <!-- Right: Waveform + FFT -->
      <div class="right-col">
        <!-- Selected sensor info -->
        <div v-if="selected" class="selected-header">
          <div>
            <h2 class="selected-title">{{ getSensorName(selected) }}</h2>
            <div class="selected-subtitle">
              <span class="font-mono">{{ selected.id }}</span>
              <span class="dot-sep">·</span>
              <span>{{ getSensorLoc(selected) }}</span>
              <span class="dot-sep">·</span>
              <el-tag :type="statusType(selected.status)" size="small">{{ statusLabel(selected.status) }}</el-tag>
            </div>
          </div>
          <div class="selected-actions">
            <el-tag v-if="live" type="success" effect="dark" size="small" class="live-tag">
              <span class="live-dot"></span>LIVE
            </el-tag>
            <el-tag v-else type="info" effect="dark" size="small" class="live-tag">
              {{ t('paused') }}
            </el-tag>
            <el-button size="small" @click="openDetail">
              <el-icon><FullScreen /></el-icon> {{ t('fullscreen') }}
            </el-button>
          </div>
        </div>

        <!-- Quick metrics -->
        <div v-if="selected" class="quick-metrics">
          <div class="qm-item">
            <span class="qm-label">{{ t('rms_label') }}<span v-if="selectedAxis !== 'all'" class="qm-axis-tag" :style="{color: axisColor(selectedAxis)}">{{ selectedAxis.toUpperCase() }}</span></span>
            <span class="qm-value" :class="selected.status">{{ axisRmsDisplay }} <small>mm/s</small></span>
          </div>
          <div class="qm-item">
            <span class="qm-label">{{ t('peak_label') }}</span>
            <span class="qm-value">{{ (selected.peak ?? 0).toFixed(2) }} <small>g</small></span>
          </div>
          <div class="qm-item">
            <span class="qm-label">{{ t('freq_label') }}</span>
            <span class="qm-value">{{ selected.freq > 0 ? (selected.freq).toFixed(1) : 'N/A' }} <small v-if="selected.freq > 0">Hz</small></span>
          </div>
          <div class="qm-item">
            <span class="qm-label">{{ t('temp_label') }}</span>
            <span class="qm-value">{{ selected.temp > 0 ? selected.temp : 'N/A' }}<small v-if="selected.temp > 0">°C</small></span>
          </div>
          <div class="qm-item">
            <el-icon :class="{'battery-low': selected.battery < 20}"><Cpu /></el-icon>
            <span class="qm-value">{{ selected.battery > 0 ? selected.battery : 'N/A' }}<small v-if="selected.battery > 0">%</small></span>
          </div>
          <div class="qm-axis-selector">
            <AxisSelector v-model="selectedAxis" />
          </div>
        </div>

        <!-- Waveform chart -->
        <el-card class="chart-panel" shadow="never">
          <template #header>
            <div class="panel-header">
              <span>{{ t('waveform') }} — {{ selected?.id }}</span>
            </div>
          </template>
          <WaveformChart
            v-if="sensorStore.waveform"
            :points="sensorStore.waveform.points"
            :axes="sensorStore.waveform.axes"
            :selected-axis="selectedAxis"
            :status="selected?.status"
            :sample-rate="sensorStore.waveform.sampleRate"
            height="200px"
          />
        </el-card>

        <!-- FFT chart -->
        <el-card class="chart-panel" shadow="never">
          <template #header>
            <div class="panel-header">
              <span>{{ t('fft_spectrum') }} — {{ selected?.id }}</span>
              <el-button size="small" type="primary" link @click="exportCSV">
                <el-icon><Download /></el-icon> {{ t('export') }}
              </el-button>
            </div>
          </template>
          <FFTChart v-if="sensorStore.fftData" :fft-data="sensorStore.fftData" :selected-axis="selectedAxis" height="260px" />
        </el-card>

        <!-- Recent Alerts panel -->
        <el-card class="panel alerts-panel" shadow="never">
          <template #header>
            <div class="panel-header">
              <span>{{ t('alerts_title') }}</span>
              <el-button link type="primary" size="small" @click="$router.push('/alerts')">{{ t('view_all') }}</el-button>
            </div>
          </template>
          <div class="alerts-list">
            <div v-if="recentAlerts.length === 0" class="no-alerts">
              <el-empty :description="t('no_alerts')" :image-size="60" />
            </div>
            <div v-for="a in recentAlerts" :key="a.id" class="alert-item">
              <div class="alert-severity" :class="a.sev"></div>
              <div class="alert-content">
                <div class="alert-msg">{{ a.msg }}</div>
                <div class="alert-meta">
                  <span class="font-mono">{{ a.sensor }}</span>
                  <span class="dot-sep">·</span>
                  <span>{{ formatAgo(a.time, lang) }}</span>
                </div>
              </div>
            </div>
          </div>
        </el-card>
      </div>
    </div>

    <!-- Sensor Detail Dialog -->
    <SensorDetailModal
      v-model="detailVisible"
      :sensor="selected"
    />
  </div>
</template>

<script setup>
import { computed, ref, onMounted, watch } from 'vue'
import { ElMessage } from 'element-plus'
import {
  Odometer, DataLine, Compass, Lightning, ArrowUp, ArrowDown,
  FullScreen, Download, Cpu
} from '@element-plus/icons-vue'
import { useSensorStore } from '@/stores/sensors'
import { useAlertStore } from '@/stores/alerts'
import { useSettingsStore } from '@/stores/settings'
import { useI18n } from '@/utils/i18n'
import { formatAgo } from '@/utils/mock'
import WaveformChart from '@/components/WaveformChart.vue'
import FFTChart from '@/components/FFTChart.vue'
import AxisSelector from '@/components/AxisSelector.vue'
import SensorDetailModal from '@/components/SensorDetailModal.vue'

const props = defineProps({ live: Boolean })

const { t } = useI18n()
const sensorStore = useSensorStore()
const alertStore = useAlertStore()
const settingsStore = useSettingsStore()

const lang = computed(() => settingsStore.lang)
const detailVisible = ref(false)
const selectedAxis = ref('all') // 'all' | 'x' | 'y' | 'z'

const selected = computed(() => sensorStore.selectedSensor)
const recentAlerts = computed(() => alertStore.alerts.slice(0, 5))

const statsCards = computed(() => {
  const d = sensorStore.dashboard
  if (!d) return []
  return [
    {
      key: 'sensors',
      icon: Cpu,
      label: t('m_active_sensors'),
      value: `${d.activeSensors}/${d.totalSensors}`,
      trend: props.live ? t('online') : t('paused'),
      trendIcon: null,
      trendClass: props.live ? 'up' : '',
      bg: '#dbeafe', color: '#2563eb'
    },
    {
      key: 'rms',
      icon: DataLine,
      label: t('m_avg_rms'),
      value: `${d.avgRms} mm/s`,
      trend: `${t('m_highest')} ${(d.highestRms ?? 0).toFixed(1)}`,
      trendIcon: null,
      trendClass: '',
      bg: '#dcfce7', color: '#16a34a'
    },
    {
      key: 'health',
      icon: Compass,
      label: t('m_fleet_health'),
      value: `${d.fleetHealth}%`,
      trend: d.hasCritical ? t('m_critical_detected') : t('m_all_nominal'),
      trendIcon: d.hasCritical ? ArrowDown : ArrowUp,
      trendClass: d.hasCritical ? 'down' : 'up',
      bg: d.hasCritical ? '#fee2e2' : '#dcfce7',
      color: d.hasCritical ? '#dc2626' : '#16a34a'
    },
    {
      key: 'temp',
      icon: Lightning,
      label: t('m_peak_temp'),
      value: d.peakTemp > 0 ? `${d.peakTemp}°C` : 'N/A',
      trend: t('m_temp_vs_yday'),
      trendIcon: ArrowUp,
      trendClass: 'down',
      bg: '#fef3c7', color: '#d97706'
    }
  ]
})

const sensorCountLabel = computed(() => {
  const nc = sensorStore.sensors.filter(s => s.status === 'normal').length
  const wc = sensorStore.sensors.filter(s => s.status === 'warning').length
  const cc = sensorStore.sensors.filter(s => s.status === 'critical').length
  return `${nc} ${t('s_normal')}, ${wc} ${t('s_warning')}, ${cc} ${t('s_critical')}`
})

function getSensorName(s) {
  if (!s) return ''
  return s.name?.[lang.value] || s.name?.en || s.id
}
function getSensorLoc(s) {
  if (!s) return ''
  return s.loc?.[lang.value] || s.loc?.en || ''
}

function statusLabel(s) {
  return { normal: t('s_normal'), warning: t('s_warning'), critical: t('s_critical'), offline: t('s_offline') }[s] || s
}
function statusType(s) {
  return { normal: 'success', warning: 'warning', critical: 'danger', offline: 'info' }[s] || 'info'
}

function healthColor(h) {
  if (h < 50) return '#ef4444'
  if (h < 75) return '#f59e0b'
  return '#22c55e'
}

const axisColors = { x: '#ef4444', y: '#22c55e', z: '#3b82f6' }
function axisColor(ax) {
  return axisColors[ax] || '#64748b'
}

// 根据选中的轴显示对应RMS
const axisRmsDisplay = computed(() => {
  if (!selected.value) return '0.00'
  if (selectedAxis.value === 'all') {
    return (selected.value.rms ?? 0).toFixed(2)
  }
  // 单轴模式：显示该轴的RMS
  const key = `vel_rms_${selectedAxis.value}`
  const val = selected.value[key]
  if (val !== undefined && val !== null) {
    return Number(val).toFixed(3)
  }
  return (selected.value.rms ?? 0).toFixed(2)
})

async function selectSensor(id) {
  await sensorStore.selectSensor(id)
}

// 页面加载时自动选择第一个传感器
onMounted(async () => {
  await sensorStore.fetchSensors()
  if (!sensorStore.selectedId && sensorStore.sensors.length > 0) {
    await sensorStore.selectSensor(sensorStore.sensors[0].id)
  }
})

// 当传感器列表变化但没有选中时，自动选中第一个
watch(() => sensorStore.sensors, (sensors) => {
  if (!sensorStore.selectedId && sensors.length > 0) {
    selectSensor(sensors[0].id)
  }
})

function openDetail() {
  detailVisible.value = true
}

function exportCSV() {
  if (!sensorStore.fftData?.bins) return
  const rows = [[t('csv_freq_hz'), t('csv_amp_mms')]]
  sensorStore.fftData.bins.forEach(b => rows.push([b.freq, b.amp]))
  const csv = rows.map(r => r.join(',')).join('\n')
  const blob = new Blob([csv], { type: 'text/csv;charset=utf-8;' })
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = `fft_${selected.value?.id || 'data'}_${Date.now()}.csv`
  a.click()
  URL.revokeObjectURL(url)
  ElMessage.success(t('csv_exported'))
}
</script>

<style scoped>
.dashboard {
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.stats-row {
  display: grid;
  grid-template-columns: repeat(4, 1fr);
  gap: 16px;
}

.stat-card {
  background: #fff;
  border-radius: 12px;
  padding: 20px;
  display: flex;
  align-items: center;
  gap: 16px;
  border: 1px solid #e2e8f0;
}

.stat-icon {
  width: 48px;
  height: 48px;
  border-radius: 12px;
  display: flex;
  align-items: center;
  justify-content: center;
  flex-shrink: 0;
}

.stat-label {
  font-size: 11px;
  font-weight: 600;
  color: #94a3b8;
  text-transform: uppercase;
  letter-spacing: 0.05em;
}

.stat-value {
  font-size: 22px;
  font-weight: 700;
  color: #0f172a;
  margin-top: 2px;
  line-height: 1.2;
}

.stat-trend {
  font-size: 12px;
  margin-top: 4px;
  display: flex;
  align-items: center;
  gap: 2px;
}
.stat-trend.up { color: #16a34a; }
.stat-trend.down { color: #dc2626; }

.main-grid {
  display: grid;
  grid-template-columns: 320px 1fr;
  gap: 16px;
}

.left-col {
  display: flex;
  flex-direction: column;
  gap: 16px;
  min-width: 0;
}

.panel :deep(.el-card__header) {
  padding: 12px 16px;
}

.panel-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
  font-size: 12px;
  font-weight: 600;
  color: #64748b;
  text-transform: uppercase;
  letter-spacing: 0.05em;
}

.sensor-list {
  display: flex;
  flex-direction: column;
  gap: 2px;
  max-height: 340px;
  overflow-y: auto;
}

.sensor-item {
  display: flex;
  align-items: center;
  gap: 10px;
  padding: 10px 12px;
  border-radius: 8px;
  cursor: pointer;
  transition: all 0.15s;
}
.sensor-item:hover { background: #f8fafc; }
.sensor-item.active { background: #eff6ff; }

.sensor-indicator {
  width: 4px;
  height: 32px;
  border-radius: 2px;
  flex-shrink: 0;
}
.sensor-indicator.normal { background: #22c55e; }
.sensor-indicator.warning { background: #f59e0b; }
.sensor-indicator.critical { background: #ef4444; }

.sensor-info { flex: 1; min-width: 0; }
.sensor-name-row {
  display: flex;
  align-items: center;
  gap: 6px;
}
.sensor-id {
  font-size: 13px;
  font-weight: 600;
  color: #0f172a;
}
.dot { display: inline-block; width: 7px; height: 7px; border-radius: 50%; }
.dot.online { background: #22c55e; }
.dot.offline { background: #94a3b8; }
.sensor-loc {
  font-size: 11px;
  color: #94a3b8;
  white-space: nowrap;
  overflow: hidden;
  text-overflow: ellipsis;
}

.sensor-metrics { text-align: right; }
.metric-val {
  font-size: 16px;
  font-weight: 700;
  font-family: var(--font-mono, "SF Mono", monospace);
  line-height: 1;
}
.metric-val.normal { color: #16a34a; }
.metric-val.warning { color: #d97706; }
.metric-val.critical { color: #dc2626; }
.metric-unit { font-size: 10px; color: #94a3b8; margin-top: 2px; }

.sensor-health {
  display: flex;
  flex-direction: column;
  align-items: center;
  gap: 2px;
}
.health-pct { font-size: 10px; color: #94a3b8; }

.alerts-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
  max-height: 280px;
  overflow-y: auto;
}
.no-alerts { padding: 16px 0; }

.alert-item {
  display: flex;
  gap: 10px;
  padding: 8px 0;
}
.alert-severity {
  width: 4px;
  border-radius: 2px;
  flex-shrink: 0;
  margin-top: 2px;
}
.alert-severity.critical { background: #ef4444; }
.alert-severity.warning { background: #f59e0b; }
.alert-severity.info { background: #94a3b8; }
.alert-msg {
  font-size: 13px;
  color: #334155;
  line-height: 1.4;
  display: -webkit-box;
  -webkit-line-clamp: 2;
  -webkit-box-orient: vertical;
  overflow: hidden;
}
.alert-meta {
  font-size: 11px;
  color: #94a3b8;
  margin-top: 4px;
  display: flex;
  align-items: center;
  gap: 6px;
}
.dot-sep { color: #cbd5e1; }

.right-col {
  display: flex;
  flex-direction: column;
  gap: 12px;
  min-width: 0;
}

.selected-header {
  display: flex;
  align-items: flex-start;
  justify-content: space-between;
}
.selected-title {
  font-size: 18px;
  font-weight: 700;
  color: #0f172a;
}
.selected-subtitle {
  font-size: 13px;
  color: #64748b;
  display: flex;
  align-items: center;
  gap: 6px;
  margin-top: 4px;
}
.selected-actions {
  display: flex;
  align-items: center;
  gap: 8px;
}
.live-tag {
  display: flex;
  align-items: center;
  gap: 4px;
}
.live-dot {
  width: 6px;
  height: 6px;
  background: #fff;
  border-radius: 50%;
  animation: pulse-live 1.5s infinite;
}
@keyframes pulse-live {
  0%, 100% { opacity: 1; }
  50% { opacity: 0.4; }
}

.quick-metrics {
  display: flex;
  flex-wrap: wrap;
  gap: 24px;
  background: #fff;
  border: 1px solid #e2e8f0;
  border-radius: 10px;
  padding: 12px 20px;
  align-items: center;
}
.qm-axis-selector {
  margin-left: auto;
  flex-shrink: 0;
}
.qm-axis-tag {
  font-size: 10px;
  font-weight: 700;
  margin-left: 4px;
  padding: 1px 5px;
  border-radius: 4px;
  background: #f1f5f9;
}
.qm-item {
  display: flex;
  align-items: center;
  gap: 6px;
  font-size: 12px;
  color: #64748b;
}
.qm-label { color: #94a3b8; font-size: 11px; text-transform: uppercase; letter-spacing: 0.03em; }
.qm-value {
  font-size: 16px;
  font-weight: 700;
  color: #0f172a;
  font-family: var(--font-mono, "SF Mono", monospace);
}
.qm-value small { font-size: 11px; font-weight: 400; color: #94a3b8; }
.qm-value.normal { color: #16a34a; }
.qm-value.warning { color: #d97706; }
.qm-value.critical { color: #dc2626; }
.battery-low { color: #ef4444 !important; }

.chart-panel :deep(.el-card__body) {
  padding: 8px 16px 12px;
}

@media (max-width: 1200px) {
  .stats-row { grid-template-columns: repeat(2, 1fr); }
  .main-grid { grid-template-columns: 1fr; }
}

@media (max-width: 600px) {
  .stats-row { grid-template-columns: 1fr; gap: 12px; }
  .dashboard, .left-col, .right-col { gap: 12px; }
  .selected-header { flex-wrap: wrap; gap: 10px; }
  .selected-header > div:first-child { min-width: 0; }
  .selected-title { overflow-wrap: anywhere; }
  .selected-subtitle { flex-wrap: wrap; }
  .selected-actions { width: 100%; justify-content: flex-end; }
  .quick-metrics { gap: 10px 14px; padding: 12px; }
  .qm-axis-selector { width: 100%; margin-left: 0; }
  .chart-panel :deep(.el-card__header) { padding: 12px; }
  .chart-panel :deep(.el-card__body) { padding: 8px 8px 12px; }
}
</style>
