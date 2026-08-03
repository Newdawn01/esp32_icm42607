<template>
  <div class="sensors-page">
    <el-card shadow="never">
      <template #header>
        <div class="page-header">
          <h2>{{ t('nav_sensors') }}</h2>
          <div class="header-actions">
            <el-input
              v-model="search"
              :placeholder="t('search_sensors')"
              :prefix-icon="Search"
              clearable
              style="width:240px"
            />
            <el-button type="primary"><el-icon><Plus /></el-icon> {{ t('add_sensor') }}</el-button>
          </div>
        </div>
      </template>

      <el-table :data="filteredSensors" stripe @row-click="openDetail" style="cursor:pointer">
        <el-table-column :label="t('col_id')" width="120">
          <template #default="{row}"><span class="font-mono">{{ row.id }}</span></template>
        </el-table-column>
        <el-table-column :label="t('col_name')" min-width="160">
          <template #default="{row}">{{ getName(row) }}</template>
        </el-table-column>
        <el-table-column :label="t('col_location')" min-width="180">
          <template #default="{row}">{{ getLoc(row) }}</template>
        </el-table-column>
        <el-table-column :label="t('detail_model')" width="130">
          <template #default="{row}"><span class="font-mono">{{ row.model }}</span></template>
        </el-table-column>
        <el-table-column :label="t('col_status')" width="100">
          <template #default="{row}">
            <el-tag :type="statusType(row.status)" size="small">{{ statusLabel(row.status) }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column :label="t('col_online')" width="90" align="center">
          <template #default="{row}">
            <el-tag :type="row.online?'success':'info'" size="small">
              {{ row.online ? t('online_yes') : t('online_no') }}
            </el-tag>
          </template>
        </el-table-column>
        <el-table-column :label="t('col_rms')" width="130" align="right">
          <template #default="{row}">
            <span :class="['rms-val', row.status]">{{ row.rms.toFixed(2) }}</span>
          </template>
        </el-table-column>
        <el-table-column :label="t('col_peak')" width="130" align="right">
          <template #default="{row}">{{ row.peak.toFixed(2) }}</template>
        </el-table-column>
        <el-table-column :label="t('temp_label')" width="90" align="right">
          <template #default="{row}">{{ row.temp > 0 ? row.temp + '°C' : 'N/A' }}</template>
        </el-table-column>
        <el-table-column :label="t('col_battery')" width="130">
          <template #default="{row}">
            <span v-if="row.battery <= 0" class="text-gray">N/A</span>
            <el-progress
              v-else
              :percentage="row.battery"
              :color="row.battery < 20 ? '#ef4444' : row.battery < 50 ? '#f59e0b' : '#22c55e'"
              :stroke-width="6"
            />
          </template>
        </el-table-column>
        <el-table-column :label="t('col_health')" width="140">
          <template #default="{row}">
            <el-progress
              :percentage="row.health"
              :color="healthColor(row.health)"
              :stroke-width="6"
            />
          </template>
        </el-table-column>
        <el-table-column :label="t('detail_firmware')" width="110">
          <template #default="{row}"><span class="font-mono">{{ row.firmware }}</span></template>
        </el-table-column>
        <el-table-column :label="t('detail_last_seen')" width="140">
          <template #default="{row}">{{ formatLastSeen(row.lastSeen) }}</template>
        </el-table-column>
        <el-table-column label="" width="80">
          <template #default="{row}">
            <el-button link type="primary" size="small" @click.stop="openDetail(row)">
              <el-icon><View /></el-icon>
            </el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <SensorDetailModal v-model="detailVisible" :sensor="currentSensor" />
  </div>
</template>

<script setup>
import { ref, computed } from 'vue'
import { Plus, View, Search } from '@element-plus/icons-vue'
import { useSensorStore } from '@/stores/sensors'
import { useSettingsStore } from '@/stores/settings'
import { useI18n } from '@/utils/i18n'
import { formatAgo } from '@/utils/mock'
import SensorDetailModal from '@/components/SensorDetailModal.vue'

const { t } = useI18n()
const sensorStore = useSensorStore()
const settingsStore = useSettingsStore()

const search = ref('')
const detailVisible = ref(false)
const currentSensor = ref(null)

const lang = computed(() => settingsStore.lang)

const filteredSensors = computed(() => {
  if (!search.value) return sensorStore.sensors
  const q = search.value.toLowerCase()
  return sensorStore.sensors.filter(s =>
    s.id.toLowerCase().includes(q) ||
    (s.name?.en || '').toLowerCase().includes(q) ||
    (s.name?.zh || '').toLowerCase().includes(q) ||
    (s.loc?.en || '').toLowerCase().includes(q) ||
    (s.loc?.zh || '').toLowerCase().includes(q)
  )
})

function getName(s) { return s.name?.[lang.value] || s.name?.en || s.id }
function getLoc(s) { return s.loc?.[lang.value] || s.loc?.en || '' }
function formatLastSeen(ts) {
  if (!ts) return '-'
  return formatAgo(ts, lang.value)
}
function statusLabel(s) { return { normal: t('s_normal'), warning: t('s_warning'), critical: t('s_critical'), offline: t('s_offline') }[s] }
function statusType(s) { return { normal: 'success', warning: 'warning', critical: 'danger', offline: 'info' }[s] || 'info' }
function healthColor(h) {
  if (h < 50) return '#ef4444'
  if (h < 75) return '#f59e0b'
  return '#22c55e'
}

function openDetail(row) {
  currentSensor.value = row
  detailVisible.value = true
}
</script>

<style scoped>
.page-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
}
.page-header h2 { font-size: 18px; font-weight: 700; margin: 0; }
.header-actions { display: flex; gap: 8px; }
.rms-val.normal { color: #16a34a; font-weight: 600; font-family: "SF Mono", monospace; }
.rms-val.warning { color: #d97706; font-weight: 600; font-family: "SF Mono", monospace; }
.rms-val.critical { color: #dc2626; font-weight: 700; font-family: "SF Mono", monospace; }
</style>
