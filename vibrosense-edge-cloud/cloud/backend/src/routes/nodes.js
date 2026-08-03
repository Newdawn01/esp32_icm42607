const express = require('express')
const { ok, fail, notFound } = require('../utils/response')
const deviceService = require('../services/deviceService')

const router = express.Router()

// GET /api/nodes - 获取传感器列表
router.get('/', async (req, res) => {
  const data = await deviceService.getSensorList()
  ok(res, data)
})

// GET /api/nodes/:id - 获取传感器详情
router.get('/:id', async (req, res) => {
  const sensor = await deviceService.getSensorDetail(req.params.id)
  if (!sensor) return notFound(res, 'Sensor not found')
  ok(res, sensor)
})

// GET /api/nodes/:id/waveform - 获取波形数据
router.get('/:id/waveform', async (req, res) => {
  const samples = parseInt(req.query.samples) || 400
  const data = deviceService.getWaveform(req.params.id, samples)
  if (!data && !deviceService.isMock()) {
    const sensor = await deviceService.getSensorDetail(req.params.id)
    if (sensor) {
      return ok(res, {
        sensorId: req.params.id,
        sampleRate: 0,
        timestamp: Date.now(),
        points: [],
        axes: {},
      })
    }
  }
  if (!data) return notFound(res, 'Sensor not found')
  ok(res, data)
})

// GET /api/nodes/:id/fft - 获取 FFT 频谱数据
router.get('/:id/fft', async (req, res) => {
  const data = deviceService.getFFT(req.params.id)
  if (!data && !deviceService.isMock()) {
    const sensor = await deviceService.getSensorDetail(req.params.id)
    if (sensor) {
      return ok(res, {
        sensorId: req.params.id,
        timestamp: Date.now(),
        bins: [],
        peaks: [],
        axes: {},
        freqRange: { min: 0, max: 200 },
      })
    }
  }
  if (!data) return notFound(res, 'Sensor not found')
  ok(res, data)
})

// GET /api/nodes/:id/history - 获取历史趋势数据
router.get('/:id/history', async (req, res) => {
  const range = req.query.range || '7d'
  const data = await deviceService.getHistory(req.params.id, range)
  if (!data) return notFound(res, 'Sensor not found')
  ok(res, data)
})

// POST /api/nodes/:id/config - 保存配置
router.post('/:id/config', async (req, res) => {
  const result = await deviceService.saveConfig(req.params.id, req.body)
  if (!result) return notFound(res, 'Sensor not found')
  ok(res, result)
})

// POST /api/nodes/:id/cmd - 发送命令（重启/自检/立即采集等）
router.post('/:id/cmd', async (req, res) => {
  const { cmd } = req.body
  if (!cmd) return fail(res, 'Command is required')
  const result = await deviceService.sendCommand(req.params.id, cmd)
  if (!result) return notFound(res, 'Sensor not found')
  ok(res, result)
})

// POST /api/nodes/:id/ota - 启动 OTA 升级
router.post('/:id/ota', (req, res) => {
  const { version } = req.body
  if (!version) return fail(res, 'Firmware version is required')
  const result = deviceService.startOTA(req.params.id, version)
  ok(res, result)
})

module.exports = router
