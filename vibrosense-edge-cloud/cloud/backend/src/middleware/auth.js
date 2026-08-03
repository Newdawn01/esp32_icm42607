/**
 * JWT 鉴权中间件
 */
const jwt = require('jsonwebtoken')
const crypto = require('crypto')
const { unauthorized } = require('../utils/response')

const JWT_SECRET = process.env.JWT_SECRET || ''
let developmentSecret = null

function getJwtSecret() {
  if (JWT_SECRET.length >= 32 && !/replace-this|change-me|dev-secret/i.test(JWT_SECRET)) {
    return JWT_SECRET
  }
  // Keep the no-config local mock workflow usable. Production and real mode
  // still require an explicitly configured secret.
  if (process.env.NODE_ENV !== 'production' && process.env.MODE !== 'real') {
    if (!developmentSecret) developmentSecret = crypto.randomBytes(32).toString('hex')
    return developmentSecret
  }
  if (JWT_SECRET.length < 32 || /replace-this|change-me|dev-secret/i.test(JWT_SECRET)) {
    throw new Error('JWT_SECRET must be configured with at least 32 non-default characters')
  }
  return JWT_SECRET
}

function signToken(payload, expiresIn) {
  let exp = expiresIn || process.env.JWT_EXPIRES_IN || '1d'
  // 纯数字字符串按秒解析（jsonwebtoken 对字符串会用 ms 库解析，纯数字会被当毫秒）
  if (typeof exp === 'string' && /^\d+$/.test(exp)) {
    exp = parseInt(exp, 10)
  }
  return jwt.sign(payload, getJwtSecret(), { expiresIn: exp })
}

function verifyToken(token) {
  try {
    return jwt.verify(token, getJwtSecret())
  } catch (e) {
    return null
  }
}

function authMiddleware(req, res, next) {
  const authHeader = req.headers.authorization
  if (!authHeader || !authHeader.startsWith('Bearer ')) {
    return unauthorized(res, 'Missing or invalid token')
  }
  const token = authHeader.slice(7)
  const payload = verifyToken(token)
  if (!payload) {
    return unauthorized(res, 'Token expired or invalid')
  }
  req.user = payload
  next()
}

module.exports = { signToken, verifyToken, authMiddleware }
