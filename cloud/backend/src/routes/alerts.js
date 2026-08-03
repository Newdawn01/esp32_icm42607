const express = require('express')
const { ok, notFound } = require('../utils/response')
const deviceService = require('../services/deviceService')

const router = express.Router()

// GET /api/alerts - 获取告警列表
router.get('/', async (req, res) => {
  const data = await deviceService.getAlerts(req.query)
  ok(res, data)
})

// POST /api/alerts/:id/ack - 确认单个告警
router.post('/:id/ack', (req, res) => {
  const result = deviceService.acknowledgeAlert(req.params.id)
  if (!result) return notFound(res, 'Alert not found')
  ok(res, result)
})

// POST /api/alerts/ack-all - 确认所有告警
router.post('/ack-all', (req, res) => {
  const result = deviceService.acknowledgeAllAlerts()
  ok(res, result)
})

module.exports = router
