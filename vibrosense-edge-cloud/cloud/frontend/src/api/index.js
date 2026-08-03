import request from './request'
import { generateSensors, getSensorById, generateAlerts, generateWaveformPoints, generateFFTData, generateHistoryData } from '@/utils/mock'

// USE_MOCK: Set to false when real backend is available
const USE_MOCK = false
const MOCK_DELAY = 300

function mockDelay(data) {
  return new Promise(resolve => setTimeout(() => resolve(data), MOCK_DELAY))
}

// --- Auth ---
export function loginApi(username, password) {
  if (USE_MOCK) {
    if (username === 'admin' && password === 'admin') {
      return mockDelay({
        token: 'mock_jwt_token_' + Date.now(),
        expiresIn: 86400,
        user: { id: 'u_001', username: 'admin', role: 'admin', displayName: 'Administrator' }
      })
    }
    return Promise.reject(new Error('Invalid credentials'))
  }
  return request.post('/auth/login', { username, password })
}

export function getMeApi() {
  if (USE_MOCK) {
    return mockDelay({ id: 'u_001', username: 'admin', role: 'admin', displayName: 'Administrator' })
  }
  return request.get('/auth/me')
}

// --- Dashboard ---
export function getDashboardApi() {
  if (USE_MOCK) {
    // generateSensors() returns the cached sensor list (with light jitter applied).
    // In mock mode the store holds the same object references, so this jitter is consistent
    // with the realtime patch loop in MainLayout (both mutate the same objects).
    const list = generateSensors()
    const onlineSensors = list.filter(s => s.online)
    const avgRms = +(onlineSensors.reduce((s, x) => s + x.rms, 0) / Math.max(1, onlineSensors.length)).toFixed(2)
    const highest = Math.max(...list.map(s => s.rms))
    const hasCritical = list.some(s => s.status === 'critical' && s.online)
    const peakTemp = Math.max(...list.filter(s => s.online).map(s => s.temp))
    return mockDelay({
      activeSensors: onlineSensors.length,
      totalSensors: list.length,
      avgRms,
      highestRms: highest,
      fleetHealth: Math.round(list.reduce((s, x) => s + x.health, 0) / list.length),
      hasCritical,
      peakTemp
    })
  }
  return request.get('/dashboard/overview')
}

// --- Sensors ---
export function getSensorsApi() {
  if (USE_MOCK) {
    const list = generateSensors()
    return mockDelay({ total: list.length, list })
  }
  return request.get('/nodes')
}

export function getSensorDetailApi(id) {
  if (USE_MOCK) {
    return mockDelay(getSensorById(id))
  }
  return request.get(`/nodes/${id}`)
}

export function getWaveformApi(id, samples = 400) {
  if (USE_MOCK) {
    const sensor = getSensorById(id)
    return mockDelay({
      sensorId: id,
      sampleRate: sensor?.config?.odr || 100,
      timestamp: Date.now(),
      points: generateWaveformPoints(samples, sensor?.online ? sensor.status : 'normal')
    })
  }
  return request.get(`/nodes/${id}/waveform`, { params: { samples } })
}

export function getFFTApi(id) {
  if (USE_MOCK) {
    const sensor = getSensorById(id)
    return mockDelay({
      sensorId: id,
      freqRange: { min: 0, max: 200 },
      ...generateFFTData(sensor.freq, sensor.online ? sensor.status : 'normal')
    })
  }
  return request.get(`/nodes/${id}/fft`)
}

export function getHistoryApi(id, range = '7d') {
  if (USE_MOCK) {
    const sensor = getSensorById(id)
    const days = range === '24h' ? 1 : range === '30d' ? 30 : range === '6h' ? 0.25 : range === '1h' ? 0.05 : range === '15m' ? 0.01 : range === '5m' ? 0.004 : 7
    return mockDelay({ sensorId: id, range, points: generateHistoryData(sensor.rms, days) })
  }
  return request.get(`/nodes/${id}/history`, { params: { range } })
}

export function saveConfigApi(id, config) {
  if (USE_MOCK) {
    // Update cached sensor config
    const sensor = getSensorById(id)
    if (sensor) {
      sensor.config = { ...sensor.config, ...config }
    }
    return mockDelay({ success: true })
  }
  return request.post(`/nodes/${id}/config`, config)
}

export function sendCommandApi(id, cmd) {
  if (USE_MOCK) {
    return mockDelay({ success: true, cmd, status: 'sent' })
  }
  return request.post(`/nodes/${id}/cmd`, { cmd })
}

export function startOTAApi(id, version) {
  if (USE_MOCK) {
    return mockDelay({ success: true, taskId: 'ota_' + Date.now() })
  }
  return request.post(`/nodes/${id}/ota`, { version })
}

export function uploadFirmwareApi(formData) {
  if (USE_MOCK) {
    return mockDelay({ success: true, version: 'v2.5.0-beta' })
  }
  return request.post('/firmware/upload', formData, {
    headers: { 'Content-Type': 'multipart/form-data' }
  })
}

// --- Alerts ---
export function getAlertsApi(params = {}) {
  if (USE_MOCK) {
    const lang = localStorage.getItem('vibrosense_lang') || 'zh'
    let alerts = generateAlerts(lang, 10)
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
    return mockDelay({ total: alerts.length, unacknowledged: alerts.filter(a => !a.acknowledged).length, list: alerts })
  }
  return request.get('/alerts', { params })
}

export function acknowledgeAlertApi(id) {
  if (USE_MOCK) {
    return mockDelay({ success: true })
  }
  return request.post(`/alerts/${id}/ack`)
}

// --- Settings ---
export function getSettingsApi() {
  if (USE_MOCK) {
    return mockDelay({
      thresholds: { rmsWarning: 5.0, rmsCritical: 8.0, peakWarning: 12.0, peakCritical: 20.0, tempWarning: 55, tempCritical: 70 },
      toggles: { autoAlert: true, predictive: true, dataRetention: false, quietHours: false, pushWeb: true, pushEmail: false, pushWechat: true },
      features: { rms: true, peak: true, fft: true, kurtosis: false }
    })
  }
  return request.get('/settings')
}

export function saveSettingsApi(settings) {
  if (USE_MOCK) {
    return mockDelay({ success: true })
  }
  return request.put('/settings', settings)
}
