/**
 * Mock 数据生成器 - 与前端 mock.js 逻辑保持一致
 * 用于没有真实 MQTT/InfluxDB 时的开发和演示
 */

const NAMES = ['主轴电机', '冷却泵', '传送带A', '传送带B', '液压泵', '空压机', '风机1号', '风机2号', '伺服电机X', '伺服电机Y']
const LOCATIONS = ['1号车间-A线', '1号车间-B线', '2号车间-C线', '2号车间-D线', '动力房', '空压站']
const MODELS = ['VibroSense-V1', 'VibroSense-V2', 'VibroSense-Mini', 'VibroSense-Pro']
const FIRMWARES = ['v2.3.1', 'v2.4.0', 'v2.4.2', 'v2.5.0-beta']
const ALERT_TEMPLATES_ZH = [
  { sev: 'critical', msg: 'RMS振动速度超过危险阈值' },
  { sev: 'critical', msg: '峰值加速度超限，疑似轴承故障' },
  { sev: 'critical', msg: '温度超过70°C，设备过热警告' },
  { sev: 'warning', msg: 'RMS振动速度超过预警阈值' },
  { sev: 'warning', msg: '温度偏高，建议检查润滑' },
  { sev: 'warning', msg: '检测到异常频率分量' },
  { sev: 'info', msg: '设备启动完成' },
  { sev: 'info', msg: '配置已更新' },
  { sev: 'info', msg: '固件升级完成' },
  { sev: 'warning', msg: '电池电量低于20%' },
  { sev: 'critical', msg: '设备离线超过5分钟' }
]
const ALERT_TEMPLATES_EN = [
  { sev: 'critical', msg: 'RMS vibration velocity exceeds critical threshold' },
  { sev: 'critical', msg: 'Peak acceleration exceeded, suspected bearing fault' },
  { sev: 'critical', msg: 'Temperature exceeds 70°C, overheating warning' },
  { sev: 'warning', msg: 'RMS vibration velocity exceeds warning threshold' },
  { sev: 'warning', msg: 'Temperature high, check lubrication' },
  { sev: 'warning', msg: 'Abnormal frequency component detected' },
  { sev: 'info', msg: 'Device startup complete' },
  { sev: 'info', msg: 'Configuration updated' },
  { sev: 'info', msg: 'Firmware upgrade completed' },
  { sev: 'warning', msg: 'Battery level below 20%' },
  { sev: 'critical', msg: 'Device offline for more than 5 minutes' }
]

function randInt(min, max) {
  return Math.floor(Math.random() * (max - min + 1)) + min
}

function pick(arr) {
  return arr[Math.floor(Math.random() * arr.length)]
}

// 传感器缓存（保持稳定，不随机跳变）
let _sensorCache = null

function generateBaseSensors() {
  const sensors = []
  for (let i = 0; i < 10; i++) {
    const online = Math.random() > 0.1
    const statusRoll = Math.random()
    let status = 'normal'
    let rms = 1 + Math.random() * 3
    if (online && statusRoll > 0.8) {
      status = 'critical'
      rms = 7 + Math.random() * 3
    } else if (online && statusRoll > 0.6) {
      status = 'warning'
      rms = 4 + Math.random() * 3
    }
    const freq = 30 + Math.random() * 60
    const peak = rms * (2.5 + Math.random() * 1.2)
    const temp = online ? (status === 'critical' ? 60 + randInt(0, 20) : status === 'warning' ? 45 + randInt(0, 15) : 35 + randInt(0, 15)) : randInt(20, 30)
    const battery = online ? (status === 'critical' ? randInt(10, 50) : randInt(40, 100)) : randInt(0, 20)
    const health = status === 'normal' ? randInt(85, 100) : status === 'warning' ? randInt(55, 80) : randInt(20, 50)

    sensors.push({
      id: `sensor_${String(i + 1).padStart(3, '0')}`,
      name: NAMES[i % NAMES.length],
      location: LOCATIONS[i % LOCATIONS.length],
      model: pick(MODELS),
      firmware: pick(FIRMWARES),
      online,
      status,
      rms: +rms.toFixed(2),
      peak: +peak.toFixed(2),
      temp,
      battery,
      health,
      freq: +freq.toFixed(1),
      ip: `192.168.1.${100 + i}`,
      mac: `A4:CF:12:${(0x10 + i).toString(16).toUpperCase()}:${randInt(0, 99).toString().padStart(2, '0')}:${randInt(0, 99).toString().padStart(2, '0')}`,
      lastSeen: online ? Date.now() - randInt(1000, 30000) : Date.now() - randInt(300000, 3600000),
      config: {
        odr: pick([100, 200, 500, 1000]),
        fftSize: pick([512, 1024, 2048, 4096]),
        rmsInterval: pick([1, 5, 10]),
        waveformInterval: pick([60, 300, 600]),
        alertEnabled: true
      }
    })
  }
  return sensors
}

function getSensors() {
  if (!_sensorCache) {
    _sensorCache = generateBaseSensors()
  }
  // 轻量 jitter，不改变 online 状态和基频
  _sensorCache.forEach(s => {
    if (s.online) {
      const jitter = s.status === 'critical' ? 0.3 : s.status === 'warning' ? 0.2 : 0.1
      s.rms = +Math.max(0.5, s.rms + (Math.random() - 0.5) * jitter).toFixed(2)
      s.peak = +(s.rms * (2.5 + Math.random() * 1.2)).toFixed(2)
      s.temp = Math.max(30, Math.min(85, s.temp + Math.round((Math.random() - 0.5) * 1)))
      s.lastSeen = Date.now() - randInt(1000, 10000)
      // 根据阈值更新状态
      if (s.rms >= 8.0) s.status = 'critical'
      else if (s.rms >= 5.0) s.status = 'warning'
      else s.status = 'normal'
      s.health = s.status === 'normal' ? Math.max(85, Math.min(100, s.health + randInt(-1, 1)))
        : s.status === 'warning' ? Math.max(55, Math.min(80, s.health + randInt(-2, 1)))
        : Math.max(20, Math.min(50, s.health + randInt(-3, 1)))
    }
  })
  return _sensorCache
}

function getSensorById(id) {
  return getSensors().find(s => s.id === id) || null
}

function generateWaveformPoints(samples = 400, status = 'normal') {
  const points = []
  const amplitude = status === 'critical' ? 6 + Math.random() * 4 : status === 'warning' ? 3 + Math.random() * 3 : 1 + Math.random() * 1.5
  const freq1 = 25 + Math.random() * 10
  const freq2 = 50 + Math.random() * 20
  const noise = status === 'critical' ? 1.5 : status === 'warning' ? 0.8 : 0.3
  for (let i = 0; i < samples; i++) {
    const t = i / 1000
    let v = amplitude * Math.sin(2 * Math.PI * freq1 * t)
    v += amplitude * 0.5 * Math.sin(2 * Math.PI * freq2 * t)
    if (status === 'critical') v += amplitude * 0.3 * Math.sin(2 * Math.PI * (freq1 * 3.1) * t)
    v += (Math.random() - 0.5) * noise
    points.push(+v.toFixed(3))
  }
  return points
}

function generateFFTData(baseFreq = 50, status = 'normal') {
  const bins = []
  const binCount = 200
  for (let i = 0; i < binCount; i++) {
    const freq = +(i * 1 + 1).toFixed(1)
    let amp = Math.random() * 0.1
    // 基频峰值
    if (Math.abs(freq - baseFreq) < 2) amp = (status === 'critical' ? 8 : status === 'warning' ? 4 : 2) + Math.random() * 0.5
    // 2倍频
    if (Math.abs(freq - baseFreq * 2) < 2) amp = (status === 'critical' ? 4 : status === 'warning' ? 2 : 0.8) + Math.random() * 0.3
    // 3倍频（轴承故障特征）
    if (status === 'critical' && Math.abs(freq - baseFreq * 3.1) < 3) amp = 3 + Math.random() * 1
    // 噪声底
    amp += Math.random() * 0.05
    bins.push({ freq, amp: +amp.toFixed(3) })
  }
  const peakFreq = bins.reduce((max, b) => b.amp > max.amp ? b : max, bins[0])
  return { bins, peakFreq: peakFreq.freq, peakAmp: peakFreq.amp }
}

function generateHistoryData(baseRms = 3, days = 7) {
  const points = []
  const now = Date.now()
  const totalPoints = Math.min(500, Math.floor(days * 24 * 12)) // 每5分钟一个点
  const interval = (days * 24 * 60 * 60 * 1000) / totalPoints
  for (let i = totalPoints; i >= 0; i--) {
    const t = now - i * interval
    const trend = Math.sin(i / 50) * 0.5
    const noise = (Math.random() - 0.5) * (baseRms > 5 ? 1.5 : 0.8)
    const v = Math.max(0.5, baseRms + trend + noise)
    points.push({ t, v: +v.toFixed(2) })
  }
  return points
}

function generateAlerts(lang = 'zh', count = 10) {
  const sensors = getSensors()
  const templates = lang === 'en' ? ALERT_TEMPLATES_EN : ALERT_TEMPLATES_ZH
  const alerts = []
  for (let i = 0; i < count; i++) {
    const tpl = pick(templates)
    const sensor = pick(sensors)
    const age = randInt(60000, 7 * 24 * 60 * 60 * 1000)
    alerts.push({
      id: `alert_${Date.now()}_${i}`,
      sev: tpl.sev,
      sensorId: sensor.id,
      sensor: sensor.name,
      msg: tpl.msg,
      time: Date.now() - age,
      acknowledged: Math.random() > 0.6
    })
  }
  return alerts.sort((a, b) => b.time - a.time)
}

function generateRealtimeAlert() {
  const sensors = getSensors()
  const onlineCritical = sensors.filter(s => s.online && s.status !== 'normal')
  const sensor = onlineCritical.length > 0 ? pick(onlineCritical) : pick(sensors.filter(s => s.online))
  const isZh = (process.env.LANG || '').startsWith('zh')
  const templates = isZh ? ALERT_TEMPLATES_ZH : ALERT_TEMPLATES_EN
  const warningTemplates = templates.filter(t => t.sev !== 'info')
  const tpl = pick(warningTemplates)
  return {
    id: `alert_${Date.now()}`,
    sev: tpl.sev,
    sensorId: sensor.id,
    sensor: sensor.name,
    msg: tpl.msg,
    time: Date.now(),
    acknowledged: false
  }
}

module.exports = {
  getSensors,
  getSensorById,
  generateWaveformPoints,
  generateFFTData,
  generateHistoryData,
  generateAlerts,
  generateRealtimeAlert
}
