// Mock data for demo purposes - replace with real API calls when backend is ready

function rand(min, max) { return min + Math.random() * (max - min) }
function randInt(min, max) { return Math.floor(rand(min, max + 1)) }

// Sensor definitions (static base data)
const baseSensors = [
  { id: 'M1-AX01', name: { en: 'Motor 1 Axial', zh: '电机1 轴向' }, loc: { en: 'Factory A / Line 3', zh: 'A工厂/3号线' }, status: 'normal', baseRms: 2.4, baseTemp: 42, baseFreq: 12.4, model: 'ICM-42607', firmware: 'v2.4.1' },
  { id: 'M1-RA02', name: { en: 'Motor 1 Radial', zh: '电机1 径向' }, loc: { en: 'Factory A / Line 3', zh: 'A工厂/3号线' }, status: 'warning', baseRms: 5.8, baseTemp: 48, baseFreq: 24.8, model: 'ICM-42607', firmware: 'v2.4.1' },
  { id: 'M2-AX01', name: { en: 'Motor 2 Axial', zh: '电机2 轴向' }, loc: { en: 'Factory B / Line 7', zh: 'B工厂/7号线' }, status: 'normal', baseRms: 1.9, baseTemp: 38, baseFreq: 49.6, model: 'ICM-42607', firmware: 'v2.4.1' },
  { id: 'M2-RA02', name: { en: 'Motor 2 Radial', zh: '电机2 径向' }, loc: { en: 'Factory B / Line 7', zh: 'B工厂/7号线' }, status: 'critical', baseRms: 9.3, baseTemp: 59, baseFreq: 49.8, model: 'ICM-42607', firmware: 'v2.4.0' },
  { id: 'P1-VB01', name: { en: 'Pump 1 Vertical', zh: '泵1 垂直' }, loc: { en: 'Pump House', zh: '泵房' }, status: 'normal', baseRms: 3.1, baseTemp: 45, baseFreq: 29.3, model: 'ICM-42607', firmware: 'v2.3.9' },
  { id: 'C1-HZ01', name: { en: 'Compressor 1', zh: '压缩机1' }, loc: { en: 'Factory B / Utility', zh: 'B工厂/公用工程' }, status: 'warning', baseRms: 6.2, baseTemp: 68, baseFreq: 98.2, model: 'ICM-42607', firmware: 'v2.4.1' }
]

// Cache generated sensor list so online status / battery / baseFreq don't change on every API call.
// Only rms/peak/temp get light jitter; online status, battery, model, firmware, baseFreq are stable
// unless explicitly invalidated (e.g. by a future WebSocket event or device reconnect).
let _sensorCache = null
const ONLINE_STATUS_JITTER_PROB = 0.002 // 0.2% chance per call to flip online (simulates transient disconnect)

export function generateSensors() {
  const now = Date.now()
  if (_sensorCache) {
    // Apply small jitter to existing cached sensors; NEVER regenerate baselines here
    _sensorCache.forEach(s => {
      if (s.online) {
        const jitter = s.status === 'critical' ? 0.3 : s.status === 'warning' ? 0.2 : 0.1
        s.rms = +Math.max(0.5, s.rms + (Math.random() - 0.5) * jitter).toFixed(2)
        s.peak = +(s.rms * (2.5 + Math.random() * 1.2)).toFixed(2)
        s.temp = Math.max(30, Math.min(85, s.temp + Math.round((Math.random() - 0.5) * 1)))
        s.lastSeen = now - randInt(5000, 60000)
        // Very rare transient offline flip
        if (Math.random() < ONLINE_STATUS_JITTER_PROB) {
          s.online = false
        }
      } else {
        // Rare recovery
        if (Math.random() < ONLINE_STATUS_JITTER_PROB * 2) {
          s.online = true
          s.lastSeen = now - randInt(1000, 5000)
        }
      }
    })
    return _sensorCache
  }

  _sensorCache = baseSensors.map(s => {
    const jitter = s.status === 'critical' ? 1.5 : s.status === 'warning' ? 0.8 : 0.3
    const rms = +(s.baseRms + rand(-jitter, jitter)).toFixed(2)
    const peak = +(rms * (2.5 + Math.random() * 1.5)).toFixed(2)
    const temp = Math.round(s.baseTemp + rand(-2, 3))
    const health = s.status === 'critical' ? randInt(10, 25) : s.status === 'warning' ? randInt(50, 70) : randInt(80, 97)
    return {
      id: s.id,
      name: s.name,
      loc: s.loc,
      status: s.status,
      rms,
      peak,
      temp,
      health,
      freq: +(s.baseFreq + rand(-0.3, 0.3)).toFixed(1),
      battery: s.id === 'P1-VB01' ? randInt(15, 22) : randInt(65, 98),
      online: s.status !== 'critical' ? Math.random() > 0.03 : Math.random() > 0.1,
      lastSeen: now - randInt(10000, 300000),
      model: s.model,
      firmware: s.firmware,
      config: {
        odr: 100, range: 4, acquireMs: 2000, intervalMs: 600000,
        rmsWarn: 5.0, rmsCrit: 8.0, peakWarn: 12.0, peakCrit: 20.0,
        tempWarn: 55, tempCrit: 70
      },
      isoClass: s.baseRms < 2 ? 'I' : s.baseRms < 4 ? 'II' : s.baseRms < 7 ? 'III' : 'IV'
    }
  })
  return _sensorCache
}

// Helper to get a single sensor by id (uses cache without jittering to avoid side-channel mutations)
export function getSensorById(id) {
  // Only read from cache; do NOT jitter here. Jitter is applied either by explicit sensor-list
  // refresh or by the realtime simulation loop in MainLayout. This prevents background waveform/FFT
  // fetches from mutating shared object references that the Pinia store holds.
  if (!_sensorCache) generateSensors() // initialize if needed
  return _sensorCache.find(s => s.id === id) || _sensorCache[0]
}

export function generateWaveformPoints(n = 400, status = 'normal') {
  const points = []
  const baseFreq = 0.08
  for (let i = 0; i < n; i++) {
    let y = Math.sin(i * baseFreq) * 0.6
    y += Math.sin(i * baseFreq * 2) * 0.3
    y += Math.sin(i * baseFreq * 3) * 0.15
    y += (Math.random() - 0.5) * 0.2
    if (status === 'warning' && i % 80 < 5) y += (Math.random() - 0.3) * 1.5
    if (status === 'critical' && i % 60 < 8) y -= (Math.random() + 0.5) * 2.5
    points.push(+y.toFixed(3))
  }
  return points
}

export function generateFFTData(baseFreq, status = 'normal') {
  const bins = []
  const noiseFloor = 1.5 + Math.random() * 1.5
  // Compute bearing frequency ONCE outside the loop so peaks and bins align
  const bearF = baseFreq * 3.5 + (Math.random() - 0.5) * 2

  for (let f = 0; f <= 200; f++) {
    let amp = noiseFloor + Math.random() * 1.0
    // 1X peak (rotor unbalance)
    if (Math.abs(f - baseFreq) < 2) amp += (status === 'critical' ? 25 : status === 'warning' ? 15 : 8) * Math.exp(-Math.abs(f - baseFreq))
    // 2X peak (misalignment)
    if (Math.abs(f - baseFreq * 2) < 3) amp += (status === 'critical' ? 10 : 6) * Math.exp(-Math.abs(f - baseFreq * 2) / 2)
    // 3X peak (looseness)
    if (Math.abs(f - baseFreq * 3) < 2) amp += 4 * Math.exp(-Math.abs(f - baseFreq * 3))
    // Bearing defect (non-integer multiple) - uses the same bearF as peaks
    if (Math.abs(f - bearF) < 3) amp += (status === 'critical' ? 6 : 3) * Math.exp(-Math.abs(f - bearF) / 1.5)
    // High freq noise
    if (f > 100 && f < 160) amp += Math.random() * 2
    bins.push({ freq: f, amp: +amp.toFixed(2) })
  }

  const causes = [
    { freq: baseFreq, ampMulti: 1, cause: { en: '1X Rotor Unbalance', zh: '1X 转子不平衡' } },
    { freq: baseFreq * 2, ampMulti: 0.5, cause: { en: '2X Misalignment', zh: '2X 不对中' } },
    { freq: baseFreq * 3, ampMulti: 0.3, cause: { en: '3X Looseness', zh: '3X 松动' } },
    { freq: bearF, ampMulti: 0.25, cause: { en: 'Bearing Defect', zh: '轴承缺陷' } },
    { freq: 130, ampMulti: 0.15, cause: { en: 'High-freq Noise', zh: '高频噪声' } }
  ]
  const peaks = causes.slice(0, status === 'critical' ? 5 : 4).map(c => {
    const fRaw = typeof c.freq === 'function' ? c.freq() : c.freq
    // 找到 bins 中最接近的 bin，让红点和柱子对齐
    const ampBin = bins.find(b => Math.abs(b.freq - fRaw) < 3) || bins.reduce((best, b) =>
      Math.abs(b.freq - fRaw) < Math.abs(best.freq - fRaw) ? b : best
    )
    return { freq: ampBin.freq, amp: ampBin.amp, cause: c.cause }
  }).sort((a, b) => b.amp - a.amp)

  return { bins, peaks, noiseFloor: +noiseFloor.toFixed(1) }
}

export function generateHistoryData(baseRms, days = 7) {
  const points = []
  const now = Date.now()
  const interval = days === 30 ? 3600000 * 4 : 3600000 // hourly (4-hourly for 30d)
  const count = days === 30 ? days * 6 : days * 24
  for (let i = count - 1; i >= 0; i--) {
    const ts = now - i * interval
    const trend = i < 24 ? (1 + (24 - i) / 24 * 0.3) : 1 // rising in last 24h
    const v = +(baseRms * trend + rand(-0.5, 0.5)).toFixed(2)
    const p = +(v * (2.5 + Math.random() * 1.5)).toFixed(2)
    const t = Math.round(42 + rand(-3, 5) + (i < 24 ? (24 - i) / 24 * 3 : 0))
    points.push({ ts, rms: v, peak: p, temp: t })
  }
  return points
}

const alertTemplates = {
  en: [
    { sev: 'critical', msg: 'Peak vibration exceeded 20mm/s threshold. Bearing wear pattern detected.' },
    { sev: 'warning', msg: 'RMS trend increasing +15% over 30 minutes. Approaching warning threshold.' },
    { sev: 'warning', msg: 'Temperature 58°C exceeds baseline by 12°C. Check cooling system.' },
    { sev: 'critical', msg: 'Vibration spike cluster at 49.8Hz. Possible imbalance detected.' },
    { sev: 'info', msg: 'Scheduled preventive maintenance due in 5 days.' },
    { sev: 'warning', msg: 'Battery level below 20% on P1-VB01. Replace soon.' },
    { sev: 'info', msg: 'Firmware v2.4.1 update completed successfully on M1-AX01.' },
  ],
  zh: [
    { sev: 'critical', msg: '峰值振动超过20mm/s阈值，检测到轴承磨损模式。' },
    { sev: 'warning', msg: 'RMS趋势30分钟内上升15%，接近警告阈值。' },
    { sev: 'warning', msg: '温度58°C超出基准12°C，请检查冷却系统。' },
    { sev: 'critical', msg: '49.8Hz处检测到振动尖峰群，可能存在不平衡。' },
    { sev: 'info', msg: '计划预防性维护将于5天后到期。' },
    { sev: 'warning', msg: 'P1-VB01电量低于20%，请尽快更换电池。' },
    { sev: 'info', msg: 'M1-AX01固件v2.4.1升级成功。' },
  ]
}

export function generateAlerts(lang = 'en', count = 7) {
  const templates = alertTemplates[lang] || alertTemplates.en
  const sensors = ['M1-AX01', 'M1-RA02', 'M2-AX01', 'M2-RA02', 'P1-VB01', 'C1-HZ01']
  const alerts = []
  for (let i = 0; i < count; i++) {
    // Pick a random template so realtime alerts aren't always the same message
    const t = templates[randInt(0, templates.length - 1)]
    const sensor = sensors[randInt(0, sensors.length - 1)]
    const timeAgo = [2 * 60000, 8 * 60000, 23 * 60000, 30 * 60000, 60 * 60000, 2 * 3600000, 5 * 3600000][i] || randInt(60000, 86400000)
    alerts.push({
      id: `alt_${Date.now()}_${i}_${Math.random().toString(36).slice(2, 7)}`,
      sensor,
      msg: t.msg,
      sev: t.sev,
      time: Date.now() - timeAgo,
      acknowledged: false
    })
  }
  return alerts.sort((a, b) => b.time - a.time)
}

export function formatAgo(ts, lang = 'en') {
  const diff = Date.now() - ts
  const s = Math.floor(diff / 1000)
  if (s < 60) return lang === 'zh' ? '刚刚' : 'just now'
  const m = Math.floor(s / 60)
  if (m < 60) return lang === 'zh' ? `${m}分钟前` : `${m}m ago`
  const h = Math.floor(m / 60)
  if (h < 24) return lang === 'zh' ? `${h}小时前` : `${h}h ago`
  const d = Math.floor(h / 24)
  return lang === 'zh' ? `${d}天前` : `${d}d ago`
}

// ISO 20816-3 thresholds
export const ISO_CLASSES = {
  I: { warn: 1.8, crit: 4.5, label: { en: 'Class I - Small Machines', zh: 'Class I - 小型机械' } },
  II: { warn: 2.8, crit: 7.1, label: { en: 'Class II - Medium Machines', zh: 'Class II - 中型机械' } },
  III: { warn: 4.5, crit: 11.2, label: { en: 'Class III - Large Machines', zh: 'Class III - 大型机械' } },
  IV: { warn: 7.1, crit: 18.0, label: { en: 'Class IV - Turbomachinery', zh: 'Class IV - 涡轮机械' } }
}
