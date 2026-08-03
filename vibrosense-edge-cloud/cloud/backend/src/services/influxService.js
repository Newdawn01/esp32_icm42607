/**
 * InfluxDB 服务封装
 * 真实模式下使用 @influxdata/influxdb-client 读写时序数据
 * telemetry 写入采用显式 flush，确保设备上报后短时间内可被查询。
 */

const { InfluxDB, Point } = require('@influxdata/influxdb-client')

let client = null
let writeApi = null
let queryApi = null
let connected = false

function init() {
  const url = process.env.INFLUXDB_URL
  const token = process.env.INFLUXDB_TOKEN
  const org = process.env.INFLUXDB_ORG
  const bucket = process.env.INFLUXDB_BUCKET

  if (!url || !token || /replace-this|change-this|dev-token/i.test(token)) {
    console.log('[InfluxDB] 未配置或使用默认 token，跳过连接')
    return false
  }

  try {
    client = new InfluxDB({ url, token })
    writeApi = client.getWriteApi(org, bucket)
    queryApi = client.getQueryApi(org)
    connected = true
    console.log('[InfluxDB] 已连接:', url)
    return true
  } catch (e) {
    console.error('[InfluxDB] 连接失败:', e.message)
    connected = false
    return false
  }
}

function isConnected() {
  return connected
}

// 写入遥测数据
function writeTelemetry(deviceId, data) {
  if (!connected) return
  try {
    const point = new Point('telemetry')
      .tag('sensorId', deviceId)
      .floatField('rms', data.rms || 0)
      .floatField('peak', data.peak || 0)
      .floatField('temp', data.temp || 0)
      .floatField('battery', data.battery || 0)
      .floatField('health', data.health || 0)
    if (data.freq) point.floatField('freq', data.freq)
    writeApi.writePoint(point)
    // Edge samples are low frequency and the dashboard expects immediate visibility.
    writeApi.flush().catch((error) => {
      console.error('[InfluxDB] flush 失败:', error.message)
    })
  } catch (e) {
    console.error('[InfluxDB] 写入失败:', e.message)
  }
}

// 写入波形数据
function writeWaveform(deviceId, points, sampleRate) {
  if (!connected) return
  // 波形数据量大，实际生产中可能需要单独 bucket 或降采样存储
}

// 写入 FFT 数据
function writeFFT(deviceId, bins) {
  if (!connected) return
}

// 辅助：执行 Flux 查询并返回结果数组
async function fluxQuery(flux) {
  if (!queryApi) return []
  const results = []
  return new Promise((resolve) => {
    queryApi.queryRows(flux, {
      next(row, tableMeta) {
        results.push(tableMeta.toObject(row))
      },
      error(e) {
        console.error('[InfluxDB] Flux 查询错误:', e.message)
        resolve(results)
      },
      complete() {
        resolve(results)
      }
    })
  })
}

// 聚合查询：Dashboard 概览
async function getOverview() {
  if (!connected) {
    return { activeSensors: 0, totalSensors: 0, avgRms: 0, highestRms: 0, fleetHealth: 0, hasCritical: false, peakTemp: 0 }
  }
  try {
    // 查最近5分钟内的最新数据点，按 sensorId 分组
    const rows = await fluxQuery(`
      from(bucket: "${process.env.INFLUXDB_BUCKET}")
        |> range(start: -5m)
        |> filter(fn: (r) => r._measurement == "telemetry")
        |> group(columns: ["sensorId", "_field"])
        |> last()
    `)

    // 按 sensorId 聚合
    const sensorMap = {}
    for (const row of rows) {
      const id = row.sensorId
      if (!sensorMap[id]) sensorMap[id] = { id, rms: 0, peak: 0, temp: 0, battery: 100, health: 100, freq: 0 }
      if (row._field === 'rms') sensorMap[id].rms = row._value
      if (row._field === 'peak') sensorMap[id].peak = row._value
      if (row._field === 'temp') sensorMap[id].temp = row._value
      if (row._field === 'battery') sensorMap[id].battery = row._value
      if (row._field === 'health') sensorMap[id].health = row._value
      if (row._field === 'freq') sensorMap[id].freq = row._value
    }

    const sensors = Object.values(sensorMap)
    const onlineSensors = sensors.filter(s => s.rms > 0)
    const avgRms = onlineSensors.length > 0
      ? +(onlineSensors.reduce((s, x) => s + x.rms, 0) / onlineSensors.length).toFixed(2)
      : 0
    const highestRms = sensors.length > 0 ? Math.max(...sensors.map(s => s.rms)) : 0
    const hasCritical = sensors.some(s => s.rms >= 8.0)
    const peakTemp = sensors.length > 0 ? Math.max(...sensors.map(s => s.temp)) : 0
    const fleetHealth = sensors.length > 0
      ? Math.round(sensors.reduce((s, x) => s + x.health, 0) / sensors.length)
      : 100

    return {
      activeSensors: onlineSensors.length,
      totalSensors: sensors.length,
      avgRms,
      highestRms: +highestRms.toFixed(2),
      fleetHealth,
      hasCritical,
      peakTemp
    }
  } catch (e) {
    console.error('[InfluxDB] getOverview 失败:', e.message)
    return { activeSensors: 0, totalSensors: 0, avgRms: 0, highestRms: 0, fleetHealth: 0, hasCritical: false, peakTemp: 0 }
  }
}

async function getSensorList() {
  if (!connected) return { total: 0, list: [] }
  try {
    const rows = await fluxQuery(`
      from(bucket: "${process.env.INFLUXDB_BUCKET}")
        |> range(start: -5m)
        |> filter(fn: (r) => r._measurement == "telemetry")
        |> group(columns: ["sensorId", "_field"])
        |> last()
    `)
    const sensorMap = {}
    for (const row of rows) {
      const id = row.sensorId
      if (!sensorMap[id]) sensorMap[id] = {
        id, rms: 0, peak: 0, temp: 0, battery: 100, health: 100, freq: 0, lastSeen: 0, online: false,
        status: 'normal',
        name: { en: id, zh: id },
        loc: { en: '-', zh: '-' },
      }
      if (row._field === 'rms') sensorMap[id].rms = row._value
      if (row._field === 'peak') sensorMap[id].peak = row._value
      if (row._field === 'temp') sensorMap[id].temp = row._value
      if (row._field === 'battery') sensorMap[id].battery = row._value
      if (row._field === 'health') sensorMap[id].health = row._value
      if (row._field === 'freq') sensorMap[id].freq = row._value
      sensorMap[id].lastSeen = row._time ? new Date(row._time).getTime() : Date.now()
      sensorMap[id].online = true
      // 根据 RMS 动态推导 status (ISO 20816-3 Class II)
      if (sensorMap[id].rms >= 11.2) sensorMap[id].status = 'critical'
      else if (sensorMap[id].rms >= 4.5) sensorMap[id].status = 'warning'
      else sensorMap[id].status = 'normal'
    }
    const list = Object.values(sensorMap)
    return { total: list.length, list }
  } catch (e) {
    console.error('[InfluxDB] getSensorList 失败:', e.message)
    return { total: 0, list: [] }
  }
}

async function getSensorDetail(id) {
  if (!connected) return null
  try {
    const rows = await fluxQuery(`
      from(bucket: "${process.env.INFLUXDB_BUCKET}")
        |> range(start: -5m)
        |> filter(fn: (r) => r._measurement == "telemetry" and r.sensorId == "${id}")
        |> last()
    `)
    if (rows.length === 0) return null
    const sensor = {
      id, rms: 0, peak: 0, temp: 0, battery: 100, health: 100, freq: 0, online: true,
      status: 'normal',
      name: { en: id, zh: id },
      loc: { en: '-', zh: '-' },
    }
    for (const row of rows) {
      if (row._field === 'rms') sensor.rms = row._value
      if (row._field === 'peak') sensor.peak = row._value
      if (row._field === 'temp') sensor.temp = row._value
      if (row._field === 'battery') sensor.battery = row._value
      if (row._field === 'health') sensor.health = row._value
      if (row._field === 'freq') sensor.freq = row._value
    }
    // 根据 RMS 动态推导 status (ISO 20816-3 Class II)
    if (sensor.rms >= 11.2) sensor.status = 'critical'
    else if (sensor.rms >= 4.5) sensor.status = 'warning'
    else sensor.status = 'normal'
    return sensor
  } catch (e) {
    console.error('[InfluxDB] getSensorDetail 失败:', e.message)
    return null
  }
}

async function getWaveform(id, samples) {
  // 波形数据量大，暂不从 InfluxDB 查询（实际应用中需降采样存储）
  return null
}

async function getFFT(id) {
  // FFT 数据暂不从 InfluxDB 查询
  return null
}

async function getHistory(id, range) {
  if (!connected) return null
  const rangeMap = { '5m': '-5m', '15m': '-15m', '1h': '-1h', '6h': '-6h', '24h': '-24h', '7d': '-7d', '30d': '-30d' }
  const start = rangeMap[range] || '-7d'
  try {
    const rows = await fluxQuery(`
      from(bucket: "${process.env.INFLUXDB_BUCKET}")
        |> range(start: ${start})
        |> filter(fn: (r) => r._measurement == "telemetry" and r.sensorId == "${id}" and r._field == "rms")
        |> aggregateWindow(every: ${range === '30d' ? '1h' : range === '7d' ? '10m' : '1m'}, fn: mean, createEmpty: false)
    `)
    const points = rows.map(r => ({ ts: new Date(r._time).getTime(), rms: Number(r._value) }))
    return { sensorId: id, range, points }
  } catch (e) {
    console.error('[InfluxDB] getHistory 失败:', e.message)
    return null
  }
}

async function getAlerts() {
  return []
}

module.exports = {
  init,
  isConnected,
  writeTelemetry,
  writeWaveform,
  writeFFT,
  getOverview,
  getSensorList,
  getSensorDetail,
  getWaveform,
  getFFT,
  getHistory,
  getAlerts
}
