const express = require('express')
const multer = require('multer')
const path = require('path')
const fs = require('fs')
const { ok, fail } = require('../utils/response')
const deviceService = require('../services/deviceService')

const router = express.Router()

const uploadDir = process.env.UPLOAD_DIR || path.join(__dirname, '../../uploads')
if (!fs.existsSync(uploadDir)) fs.mkdirSync(uploadDir, { recursive: true })

const storage = multer.diskStorage({
  destination: (req, file, cb) => cb(null, uploadDir),
  filename: (req, file, cb) => {
    const ext = path.extname(file.originalname)
    cb(null, `firmware_${Date.now()}${ext}`)
  }
})
const upload = multer({
  storage,
  fileFilter: (req, file, cb) => {
    if (path.extname(file.originalname).toLowerCase() !== '.bin') {
      return cb(new Error('Only .bin firmware files are accepted'))
    }
    cb(null, true)
  },
  limits: { fileSize: parseInt(process.env.MAX_FILE_SIZE) || 50 * 1024 * 1024 }
})

// GET /api/firmware - 获取固件列表
router.get('/', (req, res) => {
  const data = deviceService.getFirmwareList()
  ok(res, data)
})

// POST /api/firmware/upload - 上传固件
router.post('/upload', upload.single('firmware'), (req, res) => {
  if (!req.file) return fail(res, 'No file uploaded')
  const version = req.body.version || `v${Date.now()}`
  if (!/^[A-Za-z0-9._-]{1,64}$/.test(version)) return fail(res, 'Invalid firmware version')
  if (deviceService.getFirmwareList().list.some(item => item.version === version)) {
    return fail(res, 'Firmware version already exists')
  }
  const result = deviceService.saveUploadedFirmware(version, req.file.path, req.file.size)
  ok(res, result)
})

module.exports = router
