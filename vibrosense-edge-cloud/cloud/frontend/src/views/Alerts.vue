<template>
  <div class="alerts-page">
    <el-card shadow="never">
      <template #header>
        <div class="page-header">
          <h2>{{ t('alerts_title') }}</h2>
          <div class="header-actions">
            <el-input
              v-model="alertStore.search"
              :placeholder="t('search_placeholder')"
              :prefix-icon="Search"
              clearable
              style="width:240px"
              size="default"
              @keyup.enter="loadAlerts"
            />
            <el-button @click="alertStore.fetchAlerts()">
              <el-icon><Refresh /></el-icon>
            </el-button>
            <el-button type="primary" @click="ackAll" :disabled="alertStore.unacknowledged===0">
              {{ t('acknowledge_all') }}
            </el-button>
          </div>
        </div>
        <div class="filter-row">
          <el-radio-group v-model="alertStore.filter" size="default" @change="alertStore.fetchAlerts()">
            <el-radio-button value="all">{{ t('alert_filter_all') }} ({{ alertStore.alerts.length }})</el-radio-button>
            <el-radio-button value="critical">{{ t('alert_filter_critical') }}</el-radio-button>
            <el-radio-button value="warning">{{ t('alert_filter_warning') }}</el-radio-button>
            <el-radio-button value="info">{{ t('alert_filter_info') }}</el-radio-button>
          </el-radio-group>
        </div>
      </template>

      <el-table :data="alertStore.alerts" stripe style="width:100%" v-loading="alertStore.loading">
        <el-table-column label="" width="48" align="center">
          <template #default="{row}">
            <div class="sev-dot" :class="row.sev"></div>
          </template>
        </el-table-column>
        <el-table-column :label="t('col_severity')" width="100">
          <template #default="{row}">
            <el-tag :type="sevType(row.sev)" size="small">{{ sevLabel(row.sev) }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column :label="t('col_sensor')" width="120">
          <template #default="{row}">
            <span class="font-mono">{{ row.sensor }}</span>
          </template>
        </el-table-column>
        <el-table-column :label="t('col_message')" prop="msg" />
        <el-table-column :label="t('col_time')" width="160">
          <template #default="{row}">{{ formatAgo(row.time, lang) }}</template>
        </el-table-column>
        <el-table-column :label="t('col_status')" width="110">
          <template #default="{row}">
            <el-tag v-if="row.acknowledged" type="info" size="small">{{ t('acknowledged') }}</el-tag>
            <el-tag v-else type="danger" size="small">{{ t('active') }}</el-tag>
          </template>
        </el-table-column>
        <el-table-column label="" width="120">
          <template #default="{row}">
            <el-button
              v-if="!row.acknowledged"
              link type="primary" size="small"
              @click="alertStore.acknowledge(row.id)"
            >{{ t('ack_btn') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-card>
  </div>
</template>

<script setup>
import { computed, onMounted } from 'vue'
import { ElMessage } from 'element-plus'
import { Refresh, Search } from '@element-plus/icons-vue'
import { useAlertStore } from '@/stores/alerts'
import { useSettingsStore } from '@/stores/settings'
import { useI18n } from '@/utils/i18n'
import { formatAgo } from '@/utils/mock'

const { t } = useI18n()
const alertStore = useAlertStore()
const settingsStore = useSettingsStore()
const lang = computed(() => settingsStore.lang)

function sevType(s) { return { critical: 'danger', warning: 'warning', info: 'info' }[s] }
function sevLabel(s) { return { critical: t('sev_critical'), warning: t('sev_warning'), info: t('sev_info') }[s] }

async function loadAlerts() {
  await alertStore.fetchAlerts()
}

async function ackAll() {
  const pending = alertStore.alerts.filter(a => !a.acknowledged)
  for (const a of pending) {
    await alertStore.acknowledge(a.id)
  }
  ElMessage.success(t('all_acked'))
}

onMounted(() => {
  alertStore.fetchAlerts()
})
</script>

<style scoped>
.alerts-page { }
.page-header {
  display: flex;
  align-items: center;
  justify-content: space-between;
}
.page-header h2 { font-size: 18px; font-weight: 700; margin: 0; }
.header-actions { display: flex; gap: 8px; }
.filter-row { margin-top: 12px; }
.sev-dot { width: 10px; height: 10px; border-radius: 50%; margin: 0 auto; }
.sev-dot.critical { background: #ef4444; box-shadow: 0 0 6px rgba(239,68,68,0.5); }
.sev-dot.warning { background: #f59e0b; }
.sev-dot.info { background: #94a3b8; }
</style>
