<template>
  <div class="app-layout">
    <!-- Sidebar -->
    <aside class="sidebar" :class="{ collapsed }">
      <div class="sidebar-brand">
        <el-icon :size="24" color="#2563eb"><Monitor /></el-icon>
        <span v-if="!collapsed" class="brand-text">VibroSense</span>
      </div>
      <el-menu
        :default-active="route.path"
        :collapse="collapsed"
        class="sidebar-menu"
        router
        background-color="#0f172a"
        text-color="#94a3b8"
        active-text-color="#fff"
      >
        <el-menu-item index="/dashboard">
          <el-icon><Odometer /></el-icon>
          <template #title>{{ t('nav_overview') }}</template>
        </el-menu-item>
        <el-menu-item index="/sensors">
          <el-icon><Cpu /></el-icon>
          <template #title>{{ t('nav_sensors') }}</template>
        </el-menu-item>
        <el-menu-item index="/alerts">
          <el-icon><Bell /></el-icon>
          <template #title>
            {{ t('nav_alerts') }}
            <el-badge v-if="alertStore.unacknowledged > 0" :value="alertStore.unacknowledged" :max="99" class="alert-badge" />
          </template>
        </el-menu-item>
        <el-menu-item index="/settings">
          <el-icon><Setting /></el-icon>
          <template #title>{{ t('nav_settings') }}</template>
        </el-menu-item>
      </el-menu>
    </aside>

    <!-- Main area -->
    <div class="main-area" :class="{ 'sidebar-collapsed': collapsed }">
      <!-- Top bar -->
      <header class="topbar">
        <div class="topbar-left">
          <el-button text :disabled="isMobileViewport" @click="collapsed = !collapsed">
            <el-icon :size="20"><Fold v-if="!collapsed" /><Expand v-else /></el-icon>
          </el-button>
          <el-breadcrumb separator="/">
            <el-breadcrumb-item>{{ pageTitle }}</el-breadcrumb-item>
          </el-breadcrumb>
        </div>
        <div class="topbar-right">
          <el-switch
            v-model="liveMode"
            :active-text="t('live')"
            :inactive-text="t('paused')"
            inline-prompt
            size="small"
            class="live-switch"
          />
          <el-dropdown trigger="click" @command="handleLangCmd">
            <el-button text>
              {{ lang === 'zh' ? '中文' : 'EN' }}
            </el-button>
            <template #dropdown>
              <el-dropdown-menu>
                <el-dropdown-item command="zh" :disabled="lang==='zh'">中文</el-dropdown-item>
                <el-dropdown-item command="en" :disabled="lang==='en'">English</el-dropdown-item>
              </el-dropdown-menu>
            </template>
          </el-dropdown>
          <el-dropdown trigger="click" @command="handleUserCmd">
            <el-button text class="user-btn">
              <el-avatar :size="28" :style="{background:'#2563eb'}">
                <el-icon><UserFilled /></el-icon>
              </el-avatar>
              <span class="username">{{ auth.user?.displayName || auth.user?.username }}</span>
            </el-button>
            <template #dropdown>
              <el-dropdown-menu>
                <el-dropdown-item disabled>{{ auth.user?.username }}</el-dropdown-item>
                <el-dropdown-item divided command="logout">
                  <el-icon><SwitchButton /></el-icon>
                  {{ t('logout') }}
                </el-dropdown-item>
              </el-dropdown-menu>
            </template>
          </el-dropdown>
        </div>
      </header>

      <!-- Page content -->
      <main class="page-content">
        <router-view v-slot="{ Component }">
          <transition name="fade" mode="out-in">
            <component :is="Component" :live="liveMode" />
          </transition>
        </router-view>
      </main>
    </div>
  </div>
</template>

<script setup>
import { ref, computed, onMounted, onUnmounted } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { ElMessage, ElNotification, ElMessageBox } from 'element-plus'
import {
  Monitor, Odometer, Cpu, Bell, Setting, Fold, Expand,
  UserFilled, SwitchButton
} from '@element-plus/icons-vue'
import { useAuthStore } from '@/stores/auth'
import { useSensorStore } from '@/stores/sensors'
import { useAlertStore } from '@/stores/alerts'
import { useSettingsStore } from '@/stores/settings'
import { useI18n } from '@/utils/i18n'
import { generateAlerts } from '@/utils/mock'
import { io } from 'socket.io-client'

const { t } = useI18n()
const route = useRoute()
const router = useRouter()
const auth = useAuthStore()
const sensorStore = useSensorStore()
const alertStore = useAlertStore()
const settingsStore = useSettingsStore()

const collapsed = ref(false)
const isMobileViewport = ref(false)
const liveMode = ref(true)
const lang = computed(() => settingsStore.lang)

function syncMobileLayout() {
  isMobileViewport.value = window.innerWidth <= 768
  if (isMobileViewport.value) collapsed.value = true
}

const pageTitle = computed(() => {
  const titles = {
    '/dashboard': t('nav_overview'),
    '/sensors': t('nav_sensors'),
    '/alerts': t('nav_alerts'),
    '/settings': t('nav_settings')
  }
  return titles[route.path] || 'VibroSense'
})

function handleLangCmd(l) {
  settingsStore.switchLanguage(l)
}

async function handleUserCmd(cmd) {
  if (cmd === 'logout') {
    try {
      await ElMessageBox.confirm(t('confirm_logout'), t('logout'), {
        confirmButtonText: t('confirm'),
        cancelButtonText: t('cancel'),
        type: 'warning'
      })
      auth.logout()
      router.push('/login')
    } catch(e) {
      // User cancelled
    }
  }
}

// Reuse AudioContext for alert sounds
let audioCtx = null
function getAudioContext() {
  if (!audioCtx) {
    try {
      audioCtx = new (window.AudioContext || window.webkitAudioContext)()
    } catch(e) {
      return null
    }
  }
  return audioCtx
}

function playAlertSound() {
  const ctx = getAudioContext()
  if (!ctx) return
  try {
    // Resume if suspended (browser autoplay policy)
    if (ctx.state === 'suspended') ctx.resume()
    const osc = ctx.createOscillator()
    const gain = ctx.createGain()
    osc.connect(gain)
    gain.connect(ctx.destination)
    osc.frequency.value = 800
    osc.type = 'sine'
    gain.gain.setValueAtTime(0.15, ctx.currentTime)
    gain.gain.exponentialRampToValueAtTime(0.001, ctx.currentTime + 0.5)
    osc.start(ctx.currentTime)
    osc.stop(ctx.currentTime + 0.5)
  } catch(e) {}
}

// ── Socket.IO 实时通信 ──
let socket = null

function connectSocket() {
  if (socket?.connected) return

  socket = io({
    transports: ['websocket', 'polling'],
    autoConnect: true,
    reconnection: true,
    reconnectionAttempts: 5,
    reconnectionDelay: 3000
  })

  socket.on('connect', () => {
    console.log('[WS] 已连接, socketId=' + socket.id)
    // 加入实时频道
    socket.emit('subscribe:realtime')
    // 启动波形轮询（每5秒从API获取最新波形）
    if (!waveformTimer) {
      waveformTimer = setInterval(() => {
        if (!liveMode.value) return
        if (sensorStore.selectedId) {
          sensorStore.fetchWaveform(sensorStore.selectedId)
          sensorStore.fetchFFT(sensorStore.selectedId)
        }
      }, 5000)
    }
    // 启动仪表盘数据刷新（每10秒）
    if (!statsTimer) {
      statsTimer = setInterval(() => {
        if (!liveMode.value) return
        sensorStore.fetchDashboard()
      }, 10000)
    }
  })

  socket.on('disconnect', (reason) => {
    console.log('[WS] 断开:', reason)
  })

  // 传感器遥测实时更新 (后端推送 sensor:update { id, rms, peak, temp, battery, health, freq, status, lastSeen })
  socket.on('sensor:update', (data) => {
    if (!liveMode.value) return
    sensorStore.updateSensorData(data)
  })

  // 设备在线状态更新
  socket.on('device:status', (data) => {
    if (!liveMode.value) return
    if (Array.isArray(data)) {
      data.forEach(d => sensorStore.patchSensorLive(d.id, { online: d.online, lastSeen: d.lastSeen }))
    } else if (data.id) {
      sensorStore.patchSensorLive(data.id, { online: data.online, lastSeen: data.lastSeen })
    }
  })

  // 新告警推送
  socket.on('alert:new', (data) => {
    if (!liveMode.value) return
    alertStore.addAlert(data)
    ElNotification({
      title: data.sev === 'critical' ? t('sev_critical') : data.sev === 'warning' ? t('sev_warning') : t('sev_info'),
      message: data.msg,
      type: data.sev === 'critical' ? 'error' : data.sev === 'warning' ? 'warning' : 'info',
      position: 'top-right',
      duration: data.sev === 'critical' ? 0 : 5000
    })
    if (data.sev === 'critical') playAlertSound()
  })

  // OTA 进度推送
  socket.on('ota:progress', (data) => {
    console.log('[WS] OTA 进度:', data)
  })

  // 命令回执
  socket.on('cmd:ack', (data) => {
    console.log('[WS] 命令回执:', data)
  })

  // 实时波形数据（固件按需采集后推送）
  socket.on('waveform:data', (data) => {
    console.log('[WS] 波形数据:', data.sensorId, data.count, '点')
    sensorStore.setWaveform(data.sensorId, data)
  })

  // 实时 FFT 数据（固件按需采集后推送）
  socket.on('fft:data', (data) => {
    console.log('[WS] FFT 数据:', data.sensorId, data.count, '峰值')
    sensorStore.setFFT(data.sensorId, data)
  })
}

function disconnectSocket() {
  if (socket) {
    if (socket.connected) {
      socket.emit('unsubscribe:realtime')
    }
    socket.disconnect()
    socket = null
  }
}

// ── 前端降级模拟 (无后端或 Mock 模式时) ──
let dataTimer = null
let alertTimer = null
let waveformTimer = null
let statsTimer = null

function startLocalSimulation() {
  stopLocalSimulation()
  // Simulate periodic sensor metric updates every 3 seconds
  dataTimer = setInterval(() => {
    if (!liveMode.value) return
    sensorStore.sensors.forEach(s => {
      if (s.online) {
        const jitter = s.status === 'critical' ? 0.3 : s.status === 'warning' ? 0.2 : 0.1
        const newRms = +Math.max(0.5, s.rms + (Math.random() - 0.5) * jitter).toFixed(2)
        const newPeak = +(newRms * (2.5 + Math.random() * 1.2)).toFixed(2)
        const newTemp = Math.max(30, Math.min(85, s.temp + Math.round((Math.random() - 0.5) * 1)))
        sensorStore.patchSensorLive(s.id, { rms: newRms, peak: newPeak, temp: newTemp })
      }
    })
  }, 3000)

  // Refresh waveform for selected sensor every 5 seconds
  waveformTimer = setInterval(() => {
    if (!liveMode.value) return
    if (sensorStore.selectedId) {
      sensorStore.fetchWaveform(sensorStore.selectedId)
    }
  }, 5000)

  // Refresh dashboard stats every 10 seconds
  statsTimer = setInterval(() => {
    if (!liveMode.value) return
    sensorStore.fetchDashboard()
  }, 10000)

  // Simulate occasional new alerts
  alertTimer = setInterval(() => {
    if (!liveMode.value || Math.random() > 0.15) return
    const langVal = settingsStore.lang
    const newAlerts = generateAlerts(langVal, 1)
    const newAlert = newAlerts[0]
    alertStore.addAlert(newAlert)
    ElNotification({
      title: newAlert.sev === 'critical' ? t('sev_critical') : newAlert.sev === 'warning' ? t('sev_warning') : t('sev_info'),
      message: newAlert.msg,
      type: newAlert.sev === 'critical' ? 'error' : newAlert.sev === 'warning' ? 'warning' : 'info',
      position: 'top-right',
      duration: newAlert.sev === 'critical' ? 0 : 5000
    })
    if (newAlert.sev === 'critical') playAlertSound()
  }, 15000)
}

function stopLocalSimulation() {
  if (dataTimer) { clearInterval(dataTimer); dataTimer = null }
  if (alertTimer) { clearInterval(alertTimer); alertTimer = null }
  if (waveformTimer) { clearInterval(waveformTimer); waveformTimer = null }
  if (statsTimer) { clearInterval(statsTimer); statsTimer = null }
}

onMounted(async () => {
  syncMobileLayout()
  window.addEventListener('resize', syncMobileLayout)

  // 尝试连接后端 Socket.IO
  try {
    connectSocket()
  } catch(e) {
    console.warn('[WS] 连接失败，使用本地模拟:', e.message)
  }

  // 加载初始数据
  await Promise.all([
    sensorStore.fetchSensors(),
    sensorStore.fetchDashboard(),
    alertStore.fetchAlerts()
  ])
  if (sensorStore.selectedId) {
    await sensorStore.selectSensor(sensorStore.selectedId)
  }

  // Socket.IO 在 3 秒后仍未连接则启动本地模拟
  setTimeout(() => {
    if (!socket || !socket.connected) {
      console.log('[WS] 3秒未连接，启动本地实时模拟')
      startLocalSimulation()
    }
  }, 3000)
})

onUnmounted(() => {
  window.removeEventListener('resize', syncMobileLayout)
  stopLocalSimulation()
  disconnectSocket()
  if (audioCtx) {
    try { audioCtx.close() } catch(e) {}
    audioCtx = null
  }
})
</script>

<style scoped>
.app-layout {
  display: flex;
  min-height: 100vh;
}

.sidebar {
  width: 220px;
  background: #0f172a;
  flex-shrink: 0;
  display: flex;
  flex-direction: column;
  transition: width 0.2s;
  position: fixed;
  top: 0;
  left: 0;
  bottom: 0;
  z-index: 100;
}

.sidebar.collapsed {
  width: 64px;
}

.sidebar-brand {
  display: flex;
  align-items: center;
  gap: 10px;
  padding: 20px 20px 16px;
  border-bottom: 1px solid rgba(255,255,255,0.08);
}

.brand-text {
  font-size: 18px;
  font-weight: 700;
  color: #fff;
  letter-spacing: -0.02em;
}

.sidebar-menu {
  border-right: none;
  flex: 1;
  padding-top: 8px;
}

.sidebar-menu :deep(.el-menu-item) {
  height: 44px;
  line-height: 44px;
  margin: 2px 8px;
  border-radius: 8px;
}

.sidebar-menu :deep(.el-menu-item.is-active) {
  background: #2563eb !important;
  color: #fff !important;
}

.sidebar-menu :deep(.el-menu-item:hover) {
  background: rgba(255,255,255,0.08) !important;
  color: #fff !important;
}

.alert-badge {
  margin-left: auto;
}

.main-area {
  flex: 1;
  margin-left: 220px;
  display: flex;
  flex-direction: column;
  min-height: 100vh;
  min-width: 0;
  transition: margin-left 0.2s;
}

.main-area.sidebar-collapsed {
  margin-left: 64px;
}

.topbar {
  height: 56px;
  background: #fff;
  border-bottom: 1px solid #e2e8f0;
  display: flex;
  align-items: center;
  justify-content: space-between;
  padding: 0 20px;
  position: sticky;
  top: 0;
  z-index: 50;
}

.topbar-left {
  display: flex;
  align-items: center;
  gap: 16px;
}

.topbar-right {
  display: flex;
  align-items: center;
  gap: 12px;
}

.live-switch {
  --el-switch-on-color: #22c55e;
}

.user-btn {
  display: flex;
  align-items: center;
  gap: 8px;
}

.username {
  font-size: 13px;
  color: #475569;
}

.page-content {
  flex: 1;
  padding: 20px;
  background: #f1f5f9;
  min-width: 0;
}

.fade-enter-active,
.fade-leave-active {
  transition: opacity 0.15s ease;
}
.fade-enter-from,
.fade-leave-to {
  opacity: 0;
}

@media (max-width: 768px) {
  .topbar { padding: 0 8px; }
  .topbar-left { gap: 8px; min-width: 0; }
  .topbar-right { gap: 4px; min-width: 0; }
  .username { display: none; }
  .page-content { padding: 12px; }
}
</style>
