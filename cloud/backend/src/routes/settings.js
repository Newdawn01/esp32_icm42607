const express = require('express')
const { ok } = require('../utils/response')
const deviceService = require('../services/deviceService')

const router = express.Router()

// GET /api/settings
router.get('/', (req, res) => {
  const data = deviceService.getSettings()
  ok(res, data)
})

// PUT /api/settings
router.put('/', (req, res) => {
  const result = deviceService.saveSettings(req.body)
  ok(res, result)
})

module.exports = router
