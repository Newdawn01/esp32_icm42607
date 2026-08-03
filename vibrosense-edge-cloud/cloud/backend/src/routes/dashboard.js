const express = require('express')
const { ok } = require('../utils/response')
const deviceService = require('../services/deviceService')

const router = express.Router()

// GET /api/dashboard/overview
router.get('/overview', async (req, res) => {
  const data = await deviceService.getDashboardOverview()
  ok(res, data)
})

module.exports = router
