/**
 * 设备服务层
 * 封装传感器数据查询、命令下发、OTA 等业务逻辑
 * 自动在 mock/real 模式之间切换
 */

const mockData = require('../mock/data')
const mockStore = require('../mock/store')
const crypto = require('crypto')
const fs = require('fs')
const { decodeFeaturePacket, decodeWaveformPacket, decodeFFTPacket } = require('./binaryDecoder')
const { normalizeEdgeData, normalizeEdgeStatus, normalizeEdgeAlarm } = require('./edgeProtocol')

let io = null
let mqttClient = null
let influxService = null
let mockTimer = null
let isMockMode = true

function otaSigningSecret() {
  const secret = process.env.JWT_SECRET || ''
  if (secret.length < 32 || /replace-this|change-me|dev-secret/i.test(secret)) {
    throw new Error('JWT_SECRET is required for OTA signing')
  }
  return secret
}

function createFirmwareToken(version, expiresAt) {
  return crypto.createHmac('sha256', otaSigningSecret())
    .update(`${version}:${expiresAt}`)
    .digest('hex')
}

function getFirmwareFile(version, expiresAt, token) {
  if (!version || !expiresAt || !token || Number(expiresAt) < Date.now()) return null
  const expected = createFirmwareToken(version, expiresAt)
  if (token.length !== expected.length || !crypto.timingSafeEqual(Buffer.from(token), Buffer.from(expected))) return null
  const firmware = mockStore.firmwares.find(item => item.version === version && item.file)
  return firmware?.file || null
}

function init(socketIo, mqtt, influx) {
  io = socketIo
  mqttClient = mqtt
  influxService = influx

  // 判断运行模式
  const mode = process.env.MODE || 'auto'
  if (mode === 'mock') {
    isMockMode = true
    startMockRealtime()
  } else if (mode === 'real') {
    isMockMode = false
  } else {
    // auto: 检查 MQTT 是否可用
    isMockMode = !mqttClient || !mqttClient.connected
    if (isMockMode) {
      console.log('[SERVICE] MQTT 未连接，自动启用 Mock 模式')
      startMockRealtime()
    }
  }
}

// ---- Mock 模式实时推送 ----
function startMockRealtime() {
  if (mockTimer) return
  console.log('[SERVICE] Mock 实时数据推送已启动')
  // 每 3 秒推送一次传感器指标更新
  mockTimer = setInterval(() => {
    const sensors = mockData.getSensors()
    sensors.forEach(s => {
      if (s.online) {
        io.to('realtime').emit('sensor:update', {
          id: s.id,
          rms: s.rms,
          peak: s.peak,
          temp: s.temp,
          battery: s.battery,
          health: s.health,
          freq: s.freq,
          status: s.status,
          lastSeen: s.lastSeen
        })
      }
    })
    // 小概率产生新告警（每 10 秒约 1 次）
    if (Math.random() < 0.3) {
      const alert = mockData.generateRealtimeAlert()
      mockStore.alerts.unshift(alert)
      if (mockStore.alerts.length > 200) mockStore.alerts.length = 200
      mockStore.persist()
      io.emit('alert:new', alert)
    }
  }, 3000)

  // 每 10 秒推送设备状态
  setInterval(() => {
    const sensors = mockData.getSensors()
    const status = sensors.map(s => ({ id: s.id, online: s.online, lastSeen: s.lastSeen }))
    io.to('realtime').emit('device:status', status)
  }, 10000)
}

function stopMockRealtime() {
  if (mockTimer) {
    clearInterval(mockTimer)
    mockTimer = null
  }
}

// ---- 查询接口 ----

async function getDashboardOverview() {
  if (isMockMode) {
    const list = mockData.getSensors()
    const onlineSensors = list.filter(s => s.online)
    const avgRms = +(onlineSensors.reduce((s, x) => s + x.rms, 0) / Math.max(1, onlineSensors.length)).toFixed(2)
    const highest = Math.max(...list.map(s => s.rms))
    const hasCritical = list.some(s => s.status === 'critical' && s.online)
    const peakTemp = Math.max(...list.filter(s => s.online).map(s => s.temp))
    return {
      activeSensors: onlineSensors.length,
      totalSensors: list.length,
      avgRms,
      highestRms: +highest.toFixed(2),
      fleetHealth: Math.round(list.reduce((s, x) => s + x.health, 0) / list.length),
      hasCritical,
      peakTemp
    }
  }
  // TODO: 真实模式从 InfluxDB 聚合
  const result = await influxService.getOverview()
  if (result.totalSensors > 0 || telemetryCache.size === 0) return result

  const sensors = Array.from(telemetryCache.entries()).map(([id, values]) => telemetryToSensor(id, values[values.length - 1]))
  return summarizeSensors(sensors)
}

async function getSensorList() {
  if (isMockMode) {
    const list = mockData.getSensors()
    return { total: list.length, list }
  }
  const result = await influxService.getSensorList()
  if (result.total > 0 || telemetryCache.size === 0) return result
  const list = Array.from(telemetryCache.entries()).map(([id, values]) => telemetryToSensor(id, values[values.length - 1]))
  return { total: list.length, list }
}

async function getSensorDetail(id) {
  if (isMockMode) {
    return mockData.getSensorById(id)
  }
  const result = await influxService.getSensorDetail(id)
  if (result) return result
  const cache = telemetryCache.get(id)
  return cache && cache.length > 0 ? telemetryToSensor(id, cache[cache.length - 1]) : null
}

function telemetryToSensor(id, data) {
  return {
    id,
    rms: data.rms || 0,
    peak: data.peak || 0,
    temp: data.temp || 0,
    battery: data.battery || 0,
    health: data.health || 100,
    freq: data.freq || 0,
    lastSeen: data.lastSeen || data.ts || Date.now(),
    online: true,
    status: data.status || 'normal',
    name: { en: id, zh: id },
    loc: { en: '-', zh: '-' },
  }
}

function summarizeSensors(sensors) {
  const online = sensors.filter(sensor => sensor.online)
  const avgRms = online.length > 0
    ? +(online.reduce((sum, sensor) => sum + sensor.rms, 0) / online.length).toFixed(2)
    : 0
  return {
    activeSensors: online.length,
    totalSensors: sensors.length,
    avgRms,
    highestRms: sensors.length > 0 ? +Math.max(...sensors.map(sensor => sensor.rms)).toFixed(2) : 0,
    fleetHealth: sensors.length > 0
      ? Math.round(sensors.reduce((sum, sensor) => sum + sensor.health, 0) / sensors.length)
      : 100,
    hasCritical: sensors.some(sensor => sensor.status === 'critical'),
    peakTemp: sensors.length > 0 ? Math.max(...sensors.map(sensor => sensor.temp)) : 0,
  }
}

function getWaveform(id, samples = 400) {
  if (isMockMode) {
    const sensor = mockData.getSensorById(id)
    if (!sensor) return null
    return {
      sensorId: id,
      sampleRate: sensor.config?.odr || 100,
      timestamp: Date.now(),
      points: mockData.generateWaveformPoints(samples, sensor.online ? sensor.status : 'normal')
    }
  }
  // 从缓存返回最新三轴波形数据
  const wfMap = latestWaveform.get(id)
  if (wfMap) {
    const result = { sensorId: id, axes: {}, timestamp: Date.now() }
    for (const [axis, data] of Object.entries(wfMap)) {
      const axisNum = parseInt(axis)
      const axisName = axisNum === 0 ? 'x' : axisNum === 1 ? 'y' : 'z'
      // 降采样到请求数量
      if (data.points && data.points.length > samples) {
        const step = Math.ceil(data.points.length / samples)
        result.axes[axisName] = { ...data, points: data.points.filter((_, i) => i % step === 0) }
      } else {
        result.axes[axisName] = data
      }
      if (axisNum === 0) {
        result.sampleRate = data.sampleRate
        result.points = data.points  // 向后兼容：X 轴作为默认 points
      }
    }
    return result
  }
  return null
}

function getFFT(id) {
  if (isMockMode) {
    const sensor = mockData.getSensorById(id)
    if (!sensor) return null
    return {
      sensorId: id,
      freqRange: { min: 0, max: 200 },
      ...mockData.generateFFTData(sensor.freq, sensor.online ? sensor.status : 'normal')
    }
  }
  // 从缓存返回三轴FFT数据
  const fftMap = latestFFT.get(id)
  if (fftMap) {
    const result = { sensorId: id, axes: {}, timestamp: Date.now() }
    for (const [axis, data] of Object.entries(fftMap)) {
      const axisNum = parseInt(axis)
      const axisName = axisNum === 0 ? 'x' : axisNum === 1 ? 'y' : 'z'
      result.axes[axisName] = data
      if (axisNum === 0) {
        // 向后兼容：X轴作为默认数据
        result.bins = data.bins
        result.peaks = data.peaks
        result.freqRange = { min: 0, max: 200 }
      }
    }
    return result
  }
  return null
}

async function getHistory(id, range = '7d') {
  if (isMockMode) {
    const sensor = mockData.getSensorById(id)
    if (!sensor) return null
    const days = range === '24h' ? 1 : range === '30d' ? 30 : range === '6h' ? 0.25 : range === '1h' ? 0.05 : range === '15m' ? 0.01 : range === '5m' ? 0.004 : 7
    return { sensorId: id, range, points: mockData.generateHistoryData(sensor.rms, days) }
  }
  // 先尝试 InfluxDB
  if (influxService.isConnected()) {
    const influxResult = await influxService.getHistory(id, range)
    if (influxResult && influxResult.points && influxResult.points.length > 0) {
      return influxResult
    }
    // InfluxDB返回空，fall through到内存缓存
  }
  // InfluxDB不可用或无数据时，从内存缓存返回历史数据
  const cache = telemetryCache.get(id)
  if (!cache || cache.length === 0) {
    return { sensorId: id, range, points: [] }
  }
  // 根据range筛选时间范围
  const rangeMs = { '5m': 5*60*1000, '15m': 15*60*1000, '1h': 60*60*1000, '6h': 6*60*60*1000, '24h': 24*60*60*1000, '7d': 7*24*60*60*1000, '30d': 30*24*60*60*1000 }
  const cutoff = Date.now() - (rangeMs[range] || rangeMs['7d'])
  const points = cache
    .filter(p => p.ts >= cutoff)
    .map(p => ({ ts: p.ts, rms: p.rms, peak: p.peak }))
  return { sensorId: id, range, points }
}

function commandTopic(id) {
  const prefix = process.env.MQTT_COMMAND_PREFIX || 'node'
  return `${prefix}/${id}/cmd`
}

function publishMqttCommand(id, command) {
  if (!mqttClient || !mqttClient.connected) return false
  try {
    return mqttClient.publish(commandTopic(id), JSON.stringify(command)) !== false
  } catch (error) {
    console.error('[MQTT] 命令发布失败:', error.message)
    return false
  }
}

function saveConfig(id, config) {
  // 将前端配置格式转译为固件配置格式 (MQTT 下发)
  const firmwareConfig = translateConfigToFirmware(config)

  if (isMockMode) {
    const sensor = mockData.getSensorById(id)
    if (!sensor) return null
    sensor.config = { ...sensor.config, ...config }
    mockStore.configs[id] = sensor.config
    mockStore.persist()
    return { success: true, status: 'applied_mock' }
  }

  if (!mqttClient || !mqttClient.connected) {
    return { success: false, status: 'not_connected', error: 'MQTT not connected' }
  }

  // 逐字段下发到固件（固件期望 {"cmd":"update_config","key":"xxx","value":xxx}）
  let published = true
  if (mqttClient && mqttClient.connected) {
    for (const [key, value] of Object.entries(firmwareConfig)) {
      if (typeof value === 'object' && value !== null) {
        // 嵌套对象（如 acquisition、lowpower）逐字段展开
        for (const [subKey, subVal] of Object.entries(value)) {
          published = publishMqttCommand(id, { cmd: 'update_config', key: `${key}.${subKey}`, value: subVal }) && published
        }
      } else {
        published = publishMqttCommand(id, { cmd: 'update_config', key, value }) && published
      }
    }
  }

  if (!published) return { success: false, status: 'publish_failed', error: 'MQTT publish failed' }

  mockStore.configs[id] = config
  mockStore.persist()
  return { success: true, status: 'queued' }
}

/**
 * 将前端配置格式转译为固件配置格式
 * 前端: { odr, range, acquireMs, intervalMs, rmsWarn, rmsCrit, peakWarn, peakCrit, tempWarn, tempCrit }
 * 固件: { acquisition: { odr_hz, range_g, mode, fifo_enable, ... }, lowpower: { heartbeat_sec, ... },
 *         wake_detection: { threshold_mg, ... }, thresholds: { rmsWarning, ... } }
 */
function translateConfigToFirmware(frontendConfig) {
  const fw = {}
  if (frontendConfig.odr != null || frontendConfig.range != null || frontendConfig.acquireMs != null) {
    fw.acquisition = {
      odr_hz: frontendConfig.odr || 100,
      range_g: frontendConfig.range || 4,
      acquire_ms: frontendConfig.acquireMs || 1000
    }
  }
  if (frontendConfig.intervalMs != null) {
    fw.lowpower = {
      heartbeat_sec: Math.max(10, Math.floor((frontendConfig.intervalMs || 600000) / 1000))
    }
  }
  if (frontendConfig.rmsWarn != null || frontendConfig.kurtosisWarn != null) {
    fw.thresholds = {}
    if (frontendConfig.rmsWarn != null) fw.thresholds.rmsWarning = frontendConfig.rmsWarn
    if (frontendConfig.kurtosisWarn != null) fw.thresholds.kurtosisWarning = frontendConfig.kurtosisWarn
    // Critical, peak, and temperature thresholds remain cloud-side settings.
  }
  return fw
}

function sendCommand(id, cmd) {
  const firmwareCmd = translateCommandToFirmware(cmd)

  if (isMockMode) {
    const sensor = mockData.getSensorById(id)
    if (!sensor) return null
    return { success: true, cmd, status: 'sent_mock' }
  }

  if (!mqttClient || !mqttClient.connected) {
    return { success: false, status: 'not_connected', error: 'MQTT not connected' }
  }

  // 固件期望 {"cmd":"reboot"} / {"cmd":"factory_reset"} 等
  if (!publishMqttCommand(id, { cmd: firmwareCmd })) {
    return { success: false, status: 'publish_failed', error: 'MQTT publish failed' }
  }

  return { success: true, cmd, status: 'queued' }
}

/**
 * 将前端/API 命令名转译为固件识别的命令名
 * 前端: acquire_now | reboot | self_test
 * 固件: acquire     | reboot | self_test
 */
function translateCommandToFirmware(cmd) {
  const map = {
    'acquire_now': 'acquire',
    'reboot': 'reboot',
    'self_test': 'self_test',
    'restart': 'reboot'
  }
  return map[cmd] || cmd
}

function startOTA(id, version) {
  const taskId = `ota_${Date.now()}`

  if (isMockMode) {
    mockStore.otaTasks.set(taskId, {
      taskId, sensorId: id, version,
      progress: 0, status: 'downloading',
      startedAt: Date.now()
    })
    let progress = 0
    const interval = setInterval(() => {
      progress += Math.random() * 8 + 3
      if (progress >= 100) {
        progress = 100
        clearInterval(interval)
        mockStore.otaTasks.get(taskId).status = 'success'
        mockStore.otaTasks.get(taskId).progress = 100
        io.to('realtime').emit('ota:progress', { taskId, sensorId: id, progress: 100, status: 'success' })
      } else {
        mockStore.otaTasks.get(taskId).progress = Math.floor(progress)
        io.to('realtime').emit('ota:progress', { taskId, sensorId: id, progress: Math.floor(progress), status: 'downloading' })
      }
    }, 500)
    return { success: true, taskId, status: 'simulated' }
  }

  const firmware = mockStore.firmwares.find(item => item.version === version && item.file)
  if (!firmware) return { success: false, error: 'Firmware version is not uploaded' }
  if (!process.env.OTA_BASE_URL) return { success: false, error: 'OTA_BASE_URL is not configured' }
  if (!mqttClient || !mqttClient.connected) return { success: false, error: 'MQTT not connected' }

  const expiresAt = Date.now() + 10 * 60 * 1000
  const token = createFirmwareToken(version, expiresAt)
  const baseUrl = process.env.OTA_BASE_URL.replace(/\/$/, '')
  const otaUrl = `${baseUrl}/firmware/${encodeURIComponent(version)}/firmware.bin?expires=${expiresAt}&token=${token}`
  if (!publishMqttCommand(id, {
    cmd: 'ota_update',
    url: otaUrl,
    version,
    sha256: firmware.sha256
  })) return { success: false, error: 'MQTT publish failed' }
  return { success: true, taskId, status: 'queued' }
}

function getFirmwareList() {
  return {
    list: mockStore.firmwares.map(({ file, ...metadata }) => metadata)
  }
}

function saveUploadedFirmware(version, filePath, size) {
  const sha256 = crypto.createHash('sha256').update(fs.readFileSync(filePath)).digest('hex')
  mockStore.firmwares.push({ version, uploadedAt: Date.now(), size, sha256, file: filePath })
  mockStore.persist()
  return { success: true, version }
}

// ---- 告警 ----
// 告警始终使用 mockStore.alerts（checkThresholds 在所有模式下都往这里推）
function getAlerts(params = {}) {
  let alerts = mockStore.alerts
  // mock 模式下初始化模拟告警
  if (isMockMode && alerts.length === 0) {
    alerts = mockData.generateAlerts('zh', 15)
    mockStore.alerts = alerts
    mockStore.persist()
  }
  if (params.severity && params.severity !== 'all') {
    alerts = alerts.filter(a => a.sev === params.severity)
  }
  if (params.search) {
    const q = params.search.toLowerCase()
    alerts = alerts.filter(a =>
      a.msg.toLowerCase().includes(q) ||
      a.sensor.toLowerCase().includes(q)
    )
  }
  return {
    total: alerts.length,
    unacknowledged: alerts.filter(a => !a.acknowledged).length,
    list: alerts.slice(0, params.limit ? parseInt(params.limit) : 100)
  }
}

function acknowledgeAlert(id) {
  const alert = mockStore.alerts.find(a => a.id === id)
  if (alert) {
    alert.acknowledged = true
    mockStore.persist()
    return { success: true }
  }
  return null
}

function acknowledgeAllAlerts() {
  mockStore.alerts.forEach(a => { a.acknowledged = true })
  mockStore.persist()
  return { success: true, count: mockStore.alerts.length }
}

// ---- 设置 ----
function getSettings() {
  return mockStore.settings
}

function saveSettings(settings) {
  Object.assign(mockStore.settings.thresholds, settings.thresholds || {})
  Object.assign(mockStore.settings.toggles, settings.toggles || {})
  Object.assign(mockStore.settings.features, settings.features || {})
  mockStore.persist()
  return { success: true }
}

// ---- 用户 ----
function findUser(username) {
  return mockStore.users.find(u => u.username === username) || null
}

function getUserById(id) {
  return mockStore.users.find(u => u.id === id) || null
}

// ---- MQTT 消息处理 ----
function handleMQTTMessage(topic, payload) {
  console.log('[MQTT] 收到消息:', topic, '长度:', payload.length)
  const parts = topic.split('/')
  if (parts.length < 3) return
  const deviceId = parts[1]
  const type = parts[2]

  // JSON uplink from the Arduino edge firmware: vibe/<id>/{data,status,alarm}.
  // Edge telemetry/status/alarm are JSON. Waveform and FFT use the binary
  // decoders below and must not pass through JSON.parse.
  if (parts[0] === 'vibe' && ['data', 'status', 'alarm'].includes(type)) {
    try {
      const data = JSON.parse(payload.toString())
      if (type === 'data') {
        const telemetry = normalizeEdgeData(deviceId, data)
        if (!isMockMode && influxService) influxService.writeTelemetry(deviceId, telemetry)
        cacheTelemetry(deviceId, telemetry)
        io.to('realtime').emit('sensor:update', telemetry)
        checkThresholds(deviceId, telemetry)
      } else if (type === 'status') {
        const status = normalizeEdgeStatus(deviceId, data)
        mockStore.deviceStatus.set(deviceId, status)
        io.emit('device:status', status)
      } else if (type === 'alarm') {
        const alert = normalizeEdgeAlarm(deviceId, data)
        mockStore.alerts.unshift(alert)
        io.emit('alert:new', alert)
      }
    } catch (e) {
      console.error('[MQTT] Edge JSON 解析失败:', topic, e.message)
    }
    return
  }

  if (type === 'feature') {
    // 二进制特征包：使用 binaryDecoder 解码
    const telemetry = decodeFeaturePacket(payload, deviceId)
    if (!telemetry) {
      console.error('[MQTT] 二进制特征包解码失败:', topic)
      return
    }
    if (!isMockMode && influxService) {
      influxService.writeTelemetry(deviceId, telemetry)
    }
    // 缓存遥测数据到内存（InfluxDB不可用时的fallback）
    cacheTelemetry(deviceId, telemetry)
    io.to('realtime').emit('sensor:update', telemetry)
    checkThresholds(deviceId, telemetry)
    return
  }

  // 波形数据：二进制，解码后适配前端字段名再转发
  if (type === 'waveform') {
    const waveform = decodeWaveformPacket(payload, deviceId)
    if (waveform) {
      const wfData = {
        ...waveform,
        points: waveform.samples,  // 前端 WaveformChart 期望 points 字段
      }
      // 按轴缓存最新波形数据供 API 查询
      const wfMap = latestWaveform.get(deviceId) || {}
      wfMap[waveform.axis] = { ...wfData, timestamp: Date.now() }
      latestWaveform.set(deviceId, wfMap)
      io.to('realtime').emit('waveform:data', wfData)
    }
    return
  }

  // FFT 数据：二进制，解码后补充 bins/cause 字段再转发
  if (type === 'fft') {
    const fft = decodeFFTPacket(payload, deviceId)
    if (fft) {
      const fftData = {
        ...fft,
        bins: fft.peaks.map(p => ({ freq: p.freq, amp: p.amp })),  // 前端 FFTChart 要求 bins
        peaks: fft.peaks.map(p => ({ ...p, cause: '' })),           // 前端期望 peaks 含 cause
      }
      // 按轴缓存
      const fftMap = latestFFT.get(deviceId) || {}
      fftMap[fft.axis] = { ...fftData, timestamp: Date.now() }
      latestFFT.set(deviceId, fftMap)
      // 从X轴FFT峰值提取主频
      if (fft.axis === 0 && fft.peaks && fft.peaks.length > 0) {
        const maxPeak = fft.peaks.reduce((max, p) => p.amp > max.amp ? p : max, fft.peaks[0])
        if (maxPeak.freq > 0) {
          io.to('realtime').emit('sensor:update', { id: deviceId, freq: +maxPeak.freq.toFixed(1) })
        }
      }
      io.to('realtime').emit('fft:data', fftData)
    }
    return
  }

  // 其他类型：JSON 解析
  try {
    const data = JSON.parse(payload.toString())
    if (type === 'telemetry') {
      if (!isMockMode && influxService) {
        influxService.writeTelemetry(deviceId, data)
      }
      // 缓存遥测数据到内存（InfluxDB不可用时的fallback）
      cacheTelemetry(deviceId, data)
      io.to('realtime').emit('sensor:update', { id: deviceId, ...data })
      checkThresholds(deviceId, data)
    } else if (type === 'status') {
      mockStore.deviceStatus.set(deviceId, { online: data.online, lastSeen: Date.now() })
      io.emit('device:status', { id: deviceId, online: data.online, lastSeen: Date.now() })
    } else if (type === 'alert') {
      const alert = {
        id: `alert_${Date.now()}`,
        sev: data.severity || 'warning',
        sensorId: deviceId,
        sensor: data.name || deviceId,
        msg: data.message,
        time: Date.now(),
        acknowledged: false
      }
      mockStore.alerts.unshift(alert)
      io.emit('alert:new', alert)
    } else if (type === 'ack') {
      if (data.taskId) {
        io.to('realtime').emit('cmd:ack', { taskId: data.taskId, ...data })
      }
    }
  } catch (e) {
    console.error('[MQTT] 消息解析失败:', topic, e.message)
  }
}

// 告警去重：同一设备同一类型(sev+关键词)的告警，5分钟内不重复
const alertDedupMap = new Map() // key: `${deviceId}:${alertKey}` -> lastTimestamp
const ALERT_DEDUP_MS = 5 * 60 * 1000

// 最新波形/FFT缓存（供API查询，Socket.IO实时推送时更新）
const latestWaveform = new Map() // deviceId -> {0: waveform, 1: waveform, 2: waveform}
const latestFFT = new Map()      // deviceId -> {0: fftData, 1: fftData, 2: fftData}

// 遥测历史缓存（InfluxDB未连接时的fallback，最多保留2000条约16小时数据）
const telemetryCache = new Map() // deviceId -> [{ts, rms, peak, temp, health, status}, ...]
const TELEMETRY_CACHE_MAX = 2000

function checkThresholds(deviceId, data) {
  const th = mockStore.settings.thresholds
  let alert = null
  let alertKey = ''
  if (data.rms >= th.rmsCritical) {
    alert = { sev: 'critical', msg: `RMS振动速度 ${data.rms.toFixed(2)} mm/s 超过危险阈值` }
    alertKey = 'rms_critical'
  } else if (data.rms >= th.rmsWarning) {
    alert = { sev: 'warning', msg: `RMS振动速度 ${data.rms.toFixed(2)} mm/s 超过预警阈值` }
    alertKey = 'rms_warning'
  } else if (data.temp >= th.tempCritical) {
    alert = { sev: 'critical', msg: `温度 ${data.temp}°C 超过危险阈值` }
    alertKey = 'temp_critical'
  } else if (data.temp >= th.tempWarning) {
    alert = { sev: 'warning', msg: `温度 ${data.temp}°C 偏高` }
    alertKey = 'temp_warning'
  }
  if (alert && mockStore.settings.toggles.autoAlert) {
    // 去重检查
    const dedupKey = `${deviceId}:${alertKey}`
    const lastTime = alertDedupMap.get(dedupKey) || 0
    if (Date.now() - lastTime < ALERT_DEDUP_MS) {
      return // 5分钟内已发过同类告警，跳过
    }
    alertDedupMap.set(dedupKey, Date.now())

    const sensor = mockData.getSensorById(deviceId)
    const full = {
      id: `alert_${Date.now()}`,
      sev: alert.sev,
      sensorId: deviceId,
      sensor: sensor?.name || deviceId,
      msg: alert.msg,
      time: Date.now(),
      acknowledged: false
    }
    // 限制告警队列最大长度
    mockStore.alerts.unshift(full)
    if (mockStore.alerts.length > 50) {
      mockStore.alerts.length = 50
    }
    mockStore.persist()
    io.emit('alert:new', full)
  }
}

// 将遥测数据存入内存缓存（供getHistory在InfluxDB不可用时使用）
function cacheTelemetry(deviceId, data) {
  let cache = telemetryCache.get(deviceId)
  if (!cache) {
    cache = []
    telemetryCache.set(deviceId, cache)
  }
  cache.push({
    ts: Date.now(),
    rms: data.rms || 0,
    peak: data.peak || 0,
    temp: data.temp || 0,
    health: data.health || 0,
    status: data.status || 'normal',
  })
  // 限制缓存大小
  if (cache.length > TELEMETRY_CACHE_MAX) {
    cache.splice(0, cache.length - TELEMETRY_CACHE_MAX)
  }
}

// ---- Socket.IO 房间管理 ----
function joinRealtimeRoom(socket) {
  socket.join('realtime')
}

function leaveRealtimeRoom(socket) {
  socket.leave('realtime')
}

function isMock() {
  return isMockMode
}

module.exports = {
  init,
  isMock,
  getDashboardOverview,
  getSensorList,
  getSensorDetail,
  getWaveform,
  getFFT,
  getHistory,
  saveConfig,
  sendCommand,
  startOTA,
  getFirmwareList,
  saveUploadedFirmware,
  getAlerts,
  acknowledgeAlert,
  acknowledgeAllAlerts,
  getSettings,
  saveSettings,
  findUser,
  getUserById,
  handleMQTTMessage,
  joinRealtimeRoom,
  leaveRealtimeRoom,
  startMockRealtime,
  stopMockRealtime,
  getFirmwareFile
}
