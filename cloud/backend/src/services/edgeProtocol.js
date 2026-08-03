/**
 * Normalizes the JSON protocol emitted by the Arduino edge firmware.
 * The cloud service keeps one internal telemetry shape for the UI and InfluxDB.
 */

function maxOf(values) {
  return Math.max(...values.map(value => Math.abs(Number(value) || 0)))
}

function alarmToStatus(alarm) {
  if (Number(alarm) >= 3) return 'critical'
  if (Number(alarm) > 0) return 'warning'
  return 'normal'
}

function normalizeEdgeData(deviceId, data) {
  const velocity = [data.vx, data.vy, data.vz].map(Number)
  const accelPeak = [data.axp, data.ayp, data.azp].map(Number)
  const kurtosis = [data.kx, data.ky, data.kz].map(Number)
  const displacement = [data.dpx, data.dpy, data.dpz].map(Number)
  const alarm = Number(data.alarm) || 0

  return {
    id: deviceId,
    sensorId: deviceId,
    ts: Number(data.ts) || Date.now(),
    rms: +maxOf(velocity).toFixed(3),
    peak: +maxOf(accelPeak).toFixed(3),
    temp: Number(data.temp) || 0,
    battery: Number(data.battery) || 0,
    health: alarmToStatus(alarm) === 'critical' ? 20 : alarm > 0 ? 60 : 100,
    status: alarmToStatus(alarm),
    alarm,
    freq: Number(data.freq) || 0,
    velocity: { x: velocity[0] || 0, y: velocity[1] || 0, z: velocity[2] || 0 },
    kurtosis: { x: kurtosis[0] || 0, y: kurtosis[1] || 0, z: kurtosis[2] || 0 },
    accelPeak: { x: accelPeak[0] || 0, y: accelPeak[1] || 0, z: accelPeak[2] || 0 },
    displacement: { x: displacement[0] || 0, y: displacement[1] || 0, z: displacement[2] || 0 },
    lastSeen: Date.now(),
    online: true,
  }
}

function normalizeEdgeStatus(deviceId, data) {
  return {
    id: deviceId,
    online: data.online !== false,
    battery: Number(data.battery) || 0,
    rssi: Number(data.rssi) || 0,
    heap: Number(data.heap) || 0,
    uptime: Number(data.uptime) || 0,
    firmware: data.fw_ver || '',
    lastSeen: Date.now(),
  }
}

function normalizeEdgeAlarm(deviceId, data) {
  const alarm = Number(data.alarm) || 0
  return {
    id: `alarm_${Date.now()}`,
    sev: alarm >= 3 ? 'critical' : alarm > 0 ? 'warning' : 'info',
    sensorId: deviceId,
    sensor: deviceId,
    msg: data.message || `Edge alarm state: ${alarm}`,
    time: Date.now(),
    acknowledged: false,
  }
}

module.exports = {
  normalizeEdgeData,
  normalizeEdgeStatus,
  normalizeEdgeAlarm,
}
