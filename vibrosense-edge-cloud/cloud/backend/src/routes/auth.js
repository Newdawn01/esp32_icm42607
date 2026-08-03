const express = require('express')
const bcrypt = require('bcryptjs')
const { ok, fail, unauthorized } = require('../utils/response')
const { signToken, authMiddleware } = require('../middleware/auth')
const deviceService = require('../services/deviceService')

const router = express.Router()

// POST /api/auth/login
router.post('/login', async (req, res) => {
  const { username, password } = req.body
  if (!username || !password) {
    return fail(res, 'Username and password are required')
  }
  const user = deviceService.findUser(username)
  if (!user || !user.passwordHash || !(await bcrypt.compare(password, user.passwordHash))) {
    return unauthorized(res, 'Invalid username or password')
  }
  const token = signToken({ id: user.id, username: user.username, role: user.role })
  ok(res, {
    token,
    expiresIn: parseInt(process.env.JWT_EXPIRES_IN || '86400'),
    user: { id: user.id, username: user.username, role: user.role, displayName: user.displayName }
  })
})

// GET /api/auth/me
router.get('/me', authMiddleware, (req, res) => {
  // authMiddleware 已经把 user 挂载到 req
  const user = deviceService.getUserById(req.user.id)
  if (!user) return unauthorized(res, 'User not found')
  ok(res, { id: user.id, username: user.username, role: user.role, displayName: user.displayName })
})

module.exports = router
