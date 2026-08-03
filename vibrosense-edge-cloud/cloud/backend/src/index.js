/**
 * VibroSense 振动监测系统 - 后端入口
 * REST API + Socket.IO + MQTT 客户端 (Express 4 + Socket.IO 4)
 */

require('dotenv').config()
const path = require('path')
const express = require('express')
const http = require('http')
const cors = require('cors')
const { Server } = require('socket.io')
const mqtt = require('mqtt')

const { ok, serverError } = require('./utils/response')
const { authMiddleware } = require('./middleware/auth')
const deviceService = require('./services/deviceService')
const influxService = require('./services/influxService')

const mqttCredentialsConfigured = Boolean(process.env.MQTT_USERNAME && process.env.MQTT_PASSWORD)

// ---- 初始化 Express ----
const app = express()
const server = http.createServer(app)
const corsOrigins = process.env.CORS_ORIGIN
  ? process.env.CORS_ORIGIN.split(',').map(origin => origin.trim()).filter(Boolean)
  : false

// ---- 中间件 ----
app.use(cors({ origin: corsOrigins }))
app.use(express.json({ limit: '2mb' }))
app.use(express.urlencoded({ extended: true }))

// ---- 初始化 InfluxDB ----
const influxOk = influxService.init()

// ---- 初始化 MQTT 客户端 ----
let mqttClient = null
const mqttUrl = process.env.MQTT_BROKER_URL
if (mqttUrl && !mqttUrl.includes('your-') && process.env.MODE !== 'mock' && mqttCredentialsConfigured) {
  try {
    const mqttOpts = {}
    if (process.env.MQTT_USERNAME) mqttOpts.username = process.env.MQTT_USERNAME
    if (process.env.MQTT_PASSWORD) mqttOpts.password = process.env.MQTT_PASSWORD
    // TLS 支持（可选）
    if (process.env.MQTT_CA_CERT) {
      const fs = require('fs')
      mqttOpts.ca = [fs.readFileSync(process.env.MQTT_CA_CERT)]
    }
    mqttClient = mqtt.connect(mqttUrl, mqttOpts)
    mqttClient.on('connect', () => {
      console.log('[MQTT] 已连接:', mqttUrl)
      const telemetryTopic = process.env.MQTT_TOPIC_TELEMETRY || 'vibration/+/telemetry'
      const statusTopic = process.env.MQTT_TOPIC_STATUS || 'vibration/+/status'
      const featureTopic = process.env.MQTT_TOPIC_FEATURE || 'vibration/+/feature'
      const alertTopic = process.env.MQTT_TOPIC_ALERT || 'vibration/+/alert'
      const waveformTopic = 'vibration/+/waveform'
      const fftTopic = 'vibration/+/fft'
      const edgeDataTopic = process.env.MQTT_EDGE_DATA_TOPIC || 'vibe/+/data'
      const edgeStatusTopic = process.env.MQTT_EDGE_STATUS_TOPIC || 'vibe/+/status'
      const edgeAlarmTopic = process.env.MQTT_EDGE_ALARM_TOPIC || 'vibe/+/alarm'
      const edgeWaveformTopic = process.env.MQTT_EDGE_WAVEFORM_TOPIC || 'vibe/+/waveform'
      const edgeFftTopic = process.env.MQTT_EDGE_FFT_TOPIC || 'vibe/+/fft'
      mqttClient.subscribe([
        telemetryTopic, statusTopic, featureTopic, alertTopic, waveformTopic, fftTopic,
        edgeDataTopic, edgeStatusTopic, edgeAlarmTopic, edgeWaveformTopic, edgeFftTopic
      ])
      console.log('[MQTT] 已订阅:', telemetryTopic, statusTopic, featureTopic, alertTopic, waveformTopic, fftTopic, edgeDataTopic, edgeStatusTopic, edgeAlarmTopic, edgeWaveformTopic, edgeFftTopic)
    })
    mqttClient.on('error', (err) => {
      console.error('[MQTT] 连接错误:', err.message)
    })
    mqttClient.on('reconnect', () => {
      console.log('[MQTT] 重连中...')
    })
  } catch (e) {
    console.error('[MQTT] 初始化失败:', e.message)
    mqttClient = null
  }
} else {
  console.log('[MQTT] 未配置、缺少凭据或 Mock 模式，跳过连接')
}

// ---- Socket.IO ----
const io = new Server(server, {
  cors: { origin: corsOrigins },
  path: '/socket.io'
})

// 初始化设备服务（注入 io、mqtt、influx）
deviceService.init(io, mqttClient, influxService)

// MQTT 消息转发到 deviceService
if (mqttClient) {
  mqttClient.on('message', (topic, payload) => {
    deviceService.handleMQTTMessage(topic, payload)
  })
}

// Socket.IO 连接处理
io.on('connection', (socket) => {
  console.log('[Socket.IO] 客户端已连接:', socket.id)

  socket.on('subscribe:realtime', () => {
    deviceService.joinRealtimeRoom(socket)
    console.log('[Socket.IO]', socket.id, '订阅实时数据')
  })

  socket.on('unsubscribe:realtime', () => {
    deviceService.leaveRealtimeRoom(socket)
  })

  socket.on('disconnect', () => {
    deviceService.leaveRealtimeRoom(socket)
    console.log('[Socket.IO] 客户端已断开:', socket.id)
  })
})

// ---- REST 路由 ----
app.get('/api/health', (req, res) => {
  ok(res, {
    status: 'ok',
    time: new Date().toISOString(),
    mode: deviceService.isMock() ? 'mock' : 'real',
    mqttConnected: mqttClient?.connected || false,
    influxConnected: influxService.isConnected()
  })
})

// 公开路由（不需要鉴权）
app.use('/api/auth', require('./routes/auth'))

// 需要鉴权的路由
app.use('/api/dashboard', authMiddleware, require('./routes/dashboard'))
app.use('/api/nodes', authMiddleware, require('./routes/nodes'))
app.use('/api/alerts', authMiddleware, require('./routes/alerts'))
app.use('/api/settings', authMiddleware, require('./routes/settings'))
app.use('/api/firmware', authMiddleware, require('./routes/firmware'))

// Devices use a short-lived HMAC-signed URL for firmware downloads.
app.get('/firmware/:version/firmware.bin', (req, res) => {
  try {
    const filePath = deviceService.getFirmwareFile(req.params.version, req.query.expires, req.query.token)
    if (!filePath) return res.status(404).send('Firmware not found or download URL expired')
    return res.sendFile(filePath, { headers: { 'Content-Type': 'application/octet-stream' } })
  } catch (error) {
    return res.status(404).send('Firmware not found or download URL expired')
  }
})

// 404 处理
app.use('/api', (req, res) => {
  res.status(404).json({ code: 404, message: 'API endpoint not found', data: null })
})

// 全局错误处理
app.use((err, req, res, next) => {
  console.error('[ERROR]', err)
  serverError(res, err.message || 'Internal server error')
})

// ---- 静态文件（生产环境可直接托管前端 dist）----
// Docker: dist 在 /app/frontend-dist/（由 Dockerfile 拷贝）
// 本地: dist 在 ../../frontend/dist/
const fs = require('fs')
let frontendDist = path.join(__dirname, '../../frontend/dist')
if (!fs.existsSync(frontendDist)) {
  frontendDist = path.join(__dirname, '../frontend-dist')
}
if (fs.existsSync(frontendDist)) {
  app.use(express.static(frontendDist))
  app.get(/^\/(?!api|socket.io).*/, (req, res) => {
    res.sendFile(path.join(frontendDist, 'index.html'), (err) => {
      if (err) res.status(404).send('Frontend not built yet.')
    })
  })
} else {
  console.log('[SERVER] 前端 dist 目录未找到，仅提供 API 服务')
}

// ---- 启动 ----
const PORT = parseInt(process.env.PORT) || 3000

server.listen(PORT, () => {
  console.log('========================================')
  console.log('  VibroSense Backend Started')
  console.log('========================================')
  console.log(`  REST API:    http://localhost:${PORT}/api`)
  console.log(`  Socket.IO:   ws://localhost:${PORT}/socket.io`)
  console.log(`  Mode:        ${deviceService.isMock() ? 'MOCK (内存模拟)' : 'REAL (MQTT+InfluxDB)'}`)
  console.log(`  MQTT:        ${mqttClient?.connected ? mqttUrl : '未连接'}`)
  console.log(`  InfluxDB:    ${influxService.isConnected() ? '已连接' : '未连接'}`)
  console.log('========================================')
})

// 优雅退出
process.on('SIGINT', () => {
  console.log('\n[SERVER] 正在关闭...')
  deviceService.stopMockRealtime()
  if (mqttClient) mqttClient.end()
  server.close(() => process.exit(0))
})
