const assert = require('assert')
const { spawnSync } = require('child_process')
const crypto = require('crypto')
const fs = require('fs')
const os = require('os')
const path = require('path')

process.env.JWT_SECRET = 'security-regression-secret-01234567890123456789'
process.env.MODE = 'real'
process.env.MQTT_COMMAND_PREFIX = 'vibe'

const { authMiddleware, signToken, verifyToken } = require('../src/middleware/auth')
const deviceService = require('../src/services/deviceService')
const mockStore = require('../src/mock/store')

function responseRecorder() {
  return {
    statusCode: 200,
    body: null,
    status(code) {
      this.statusCode = code
      return this
    },
    json(body) {
      this.body = body
      return this
    },
  }
}

// /api/auth/me is protected by the same middleware mounted on the route.
const missingTokenResponse = responseRecorder()
authMiddleware({ headers: {} }, missingTokenResponse, () => assert.fail('missing token was accepted'))
assert.equal(missingTokenResponse.statusCode, 401)

const token = signToken({ id: 'u_001', username: 'admin', role: 'admin' }, '60s')
assert.equal(verifyToken(token).username, 'admin')
assert.equal(verifyToken('invalid-token'), null)
const shortSecretCheck = spawnSync(process.execPath, ['-e', "process.env.JWT_SECRET = 'short'; const { signToken } = require('./src/middleware/auth'); signToken({ id: 'x' })"], {
  cwd: path.join(__dirname, '..'),
  encoding: 'utf8'
})
assert.notEqual(shortSecretCheck.status, 0)

deviceService.init({}, null, { isConnected: () => false })
assert.equal(deviceService.sendCommand('M1-AX01', 'reboot').success, false)
assert.equal(deviceService.saveConfig('M1-AX01', { odr: 100 }).success, false)

deviceService.init({}, { connected: true, publish: () => false }, { isConnected: () => false })
assert.equal(deviceService.sendCommand('M1-AX01', 'reboot').status, 'publish_failed')
assert.equal(deviceService.saveConfig('M1-AX01', { odr: 100 }).status, 'publish_failed')

const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'vibrosense-security-'))
const firmwarePath = path.join(tempDir, 'firmware.bin')
fs.writeFileSync(firmwarePath, Buffer.from('firmware-test'))
const version = 'v-test-security'
const expiresAt = Date.now() + 60_000
const tokenValue = crypto.createHmac('sha256', process.env.JWT_SECRET)
  .update(`${version}:${expiresAt}`)
  .digest('hex')
mockStore.firmwares.push({ version, file: firmwarePath, sha256: 'unused' })
assert.equal(deviceService.getFirmwareFile(version, expiresAt, tokenValue), firmwarePath)
assert.equal(deviceService.getFirmwareFile(version, expiresAt, 'bad-token'), null)
assert.equal(deviceService.getFirmwareFile(version, Date.now() - 1, tokenValue), null)
mockStore.firmwares.pop()
fs.rmSync(tempDir, { recursive: true, force: true })

console.log('security regression tests passed')
