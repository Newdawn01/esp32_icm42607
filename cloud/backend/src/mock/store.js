/**
 * Runtime state with a small JSON persistence layer for local deployments.
 * High-volume telemetry remains in InfluxDB; this file stores control-plane state.
 */

const fs = require('fs')
const path = require('path')
const bcrypt = require('bcryptjs')

const dataDir = process.env.DATA_DIR || path.join(__dirname, '../../data')
const stateFile = path.join(dataDir, 'control-plane.json')

function readPersistedState() {
  try {
    return JSON.parse(fs.readFileSync(stateFile, 'utf8'))
  } catch (error) {
    if (error.code !== 'ENOENT') console.error('[STORE] 无法读取持久化状态:', error.message)
    return {}
  }
}

const persisted = readPersistedState()

const defaultSettings = {
  thresholds: { rmsWarning: 4.5, rmsCritical: 11.2, peakWarning: 12.0, peakCritical: 20.0, tempWarning: 55, tempCritical: 70 },
  toggles: { autoAlert: true, predictive: true, dataRetention: false, quietHours: false, pushWeb: true, pushEmail: false, pushWechat: true },
  features: { rms: true, peak: true, fft: true, kurtosis: false }
}

function bootstrapUsers() {
  if (Array.isArray(persisted.users) && persisted.users.length > 0) {
    const safeUsers = persisted.users
      .filter(user => user && user.passwordHash)
      .map(({ password, ...user }) => user)
    if (safeUsers.length > 0) return safeUsers
  }
  const localMockMode = process.env.NODE_ENV !== 'production' && process.env.MODE !== 'real'
  const password = process.env.ADMIN_PASSWORD || (localMockMode ? 'admin123' : '')
  if (!password || (!localMockMode && password.length < 12)) return []
  if (!process.env.ADMIN_PASSWORD && localMockMode) {
    console.warn('[STORE] 使用本地 Mock 开发账号 admin/admin123；生产环境必须设置 ADMIN_PASSWORD')
  }
  return [{ id: 'u_001', username: 'admin', passwordHash: bcrypt.hashSync(password, 12), role: 'admin', displayName: 'Administrator' }]
}

const store = {
  // 设备在线状态（id -> { online, lastSeen })
  deviceStatus: new Map(),
  // 告警列表
  alerts: Array.isArray(persisted.alerts) ? persisted.alerts : [],
  // OTA 任务
  otaTasks: new Map(),
  // 待下发命令回执
  pendingCommands: new Map(),
  // 系统设置
  settings: persisted.settings || defaultSettings,
  // 用户只保存 passwordHash，不保存明文密码。
  users: bootstrapUsers(),
  // 固件版本列表
  firmwares: Array.isArray(persisted.firmwares) ? persisted.firmwares : [
    { version: 'v2.3.1', uploadedAt: Date.now() - 30 * 86400000, size: 1240000 },
    { version: 'v2.4.0', uploadedAt: Date.now() - 14 * 86400000, size: 1280000 },
    { version: 'v2.4.2', uploadedAt: Date.now() - 3 * 86400000, size: 1310000 }
  ],
  configs: persisted.configs || {}
}

function persist() {
  const snapshot = { alerts: store.alerts, settings: store.settings, users: store.users, firmwares: store.firmwares, configs: store.configs }
  try {
    fs.mkdirSync(dataDir, { recursive: true })
    const tmpFile = `${stateFile}.tmp`
    fs.writeFileSync(tmpFile, JSON.stringify(snapshot, null, 2), 'utf8')
    fs.renameSync(tmpFile, stateFile)
  } catch (error) {
    console.error('[STORE] 持久化状态失败:', error.message)
  }
}

store.persist = persist

// Rewrite legacy state once so a previously persisted plaintext password is
// removed even when the application receives no subsequent write request.
if (Array.isArray(persisted.users)) persist()

module.exports = store
