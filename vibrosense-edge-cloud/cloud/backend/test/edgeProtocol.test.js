const assert = require('assert')
const {
  normalizeEdgeData,
  normalizeEdgeStatus,
  normalizeEdgeAlarm,
} = require('../src/services/edgeProtocol')

const telemetry = normalizeEdgeData('ABC123', {
  ts: 123,
  vx: 1.2,
  vy: -2.4,
  vz: 0.5,
  kx: 3,
  ky: 4,
  kz: 5,
  axp: 0.1,
  ayp: 0.8,
  azp: 0.4,
  dpx: 10,
  dpy: 20,
  dpz: 30,
  alarm: 2,
  temp: 42.5,
  battery: 88,
})

assert.equal(telemetry.id, 'ABC123')
assert.equal(telemetry.rms, 2.4)
assert.equal(telemetry.peak, 0.8)
assert.equal(telemetry.status, 'warning')
assert.equal(telemetry.velocity.y, -2.4)
assert.equal(telemetry.temp, 42.5)

const status = normalizeEdgeStatus('ABC123', { online: true, rssi: -55, fw_ver: '1.0.0' })
assert.equal(status.id, 'ABC123')
assert.equal(status.rssi, -55)

const alarm = normalizeEdgeAlarm('ABC123', { alarm: 3, message: 'critical' })
assert.equal(alarm.sev, 'critical')
assert.equal(alarm.sensorId, 'ABC123')

console.log('edge protocol tests passed')
