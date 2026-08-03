/**
 * 二进制特征包解码器
 *
 * 将 ESP32 固件的 205B feature_packet_t 二进制包
 * 转译为后端可消费的 JSON 格式
 *
 * 包布局 (1字节对齐，共205字节):
 *   Offset  Size  Field
 *   0       2     magic       (0x55AA)
 *   2       1     version     (协议版本)
 *   3       1     type        (包类型)
 *   4       4     node_id     (uint32 FNV-1a hash)
 *   8       8     ts          (uint64 时间戳ms)
 *   16      2     len         (负载长度)
 *   18      4     duration_ms (采样时长ms)
 *   22      2     sample_rate (采样率Hz)
 *   24      1     wake_reason (唤醒原因)
 *   25      2     battery_mv  (电池电压mV)
 *   27      1     temp_c      (温度℃, int8)
 *   28      12    vel_rms_xyz (float[3] 速度RMS mm/s)
 *   40      12    acc_rms_xyz (float[3] 加速度RMS mg)
 *   52      12    kurt_xyz    (float[3] 峭度)
 *   64      12    crest_xyz   (float[3] 峰值因子)
 *   76      4     acc_peak_mag (float 加速度峰值合成 mg)
 *   80      4     disp_rms_mag (float 位移RMS合成 μm)
 *   84      1     fft_count   (FFT峰值数量)
 *   85      120   fft_top[30] (float[30] FFT Top-30 峰值幅度 mg)
 *   205     合计
 */

// magic 常量
const FEAT_MAGIC = 0x5A5A
const FEAT_PACKET_SIZE = 205

/**
 * 将 Buffer 解析为 JSON 遥测对象
 * @param {Buffer} buffer - 205字节二进制包
 * @param {string} deviceId - 设备ID (MQTT topic 中的 node_id 字符串)
 * @returns {Object|null} 解析后的遥测数据对象，解析失败返回 null
 */
function decodeFeaturePacket(buffer, deviceId) {
  if (!buffer || buffer.length < FEAT_PACKET_SIZE) {
    console.error('[BinaryDecoder] 数据长度不足:', buffer?.length)
    return null
  }

  // 验证 magic
  const magic = buffer.readUInt16LE(0)
  if (magic !== FEAT_MAGIC) {
    console.error('[BinaryDecoder] magic 不匹配: 0x' + magic.toString(16))
    return null
  }

  try {
    const version = buffer.readUInt8(2)
    const type = buffer.readUInt8(3)
    const nodeId = buffer.readUInt32LE(4)
    const ts = Number(buffer.readBigUInt64LE(8))
    const durationMs = buffer.readUInt32LE(18)
    const sampleRate = buffer.readUInt16LE(22)
    const wakeReason = buffer.readUInt8(24)
    const batteryMv = buffer.readUInt16LE(25)
    const tempC = buffer.readInt8(27)

    // 三轴 float 数组
    const velRmsX = buffer.readFloatLE(28)
    const velRmsY = buffer.readFloatLE(32)
    const velRmsZ = buffer.readFloatLE(36)
    const accRmsX = buffer.readFloatLE(40)
    const accRmsY = buffer.readFloatLE(44)
    const accRmsZ = buffer.readFloatLE(48)
    const kurtX = buffer.readFloatLE(52)
    const kurtY = buffer.readFloatLE(56)
    const kurtZ = buffer.readFloatLE(60)
    const crestX = buffer.readFloatLE(64)
    const crestY = buffer.readFloatLE(68)
    const crestZ = buffer.readFloatLE(72)
    const accPeakMag = buffer.readFloatLE(76)
    const dispRmsMag = buffer.readFloatLE(80)
    const fftCount = buffer.readUInt8(84)

    // FFT Top-30
    const fftTop = []
    for (let i = 0; i < 30; i++) {
      fftTop.push(buffer.readFloatLE(85 + i * 4))
    }

    // ---- 计算合成/派生值 ----

    // 三轴速度 RMS 矢量合成幅值 (mm/s) = √(x² + y² + z²)
    const velRmsVector = Math.sqrt(velRmsX * velRmsX + velRmsY * velRmsY + velRmsZ * velRmsZ)
    // 三轴速度 RMS 最大值 (mm/s) — ISO 20816 标准推荐：取三轴中最大值作为主判据
    const velRmsMax = Math.max(velRmsX, velRmsY, velRmsZ)
    // 前端主 RMS 使用三轴最大值（ISO 20816 标准）
    const velRmsComp = velRmsMax

    // 电池电压 → 百分比估算
    const batteryV = batteryMv / 1000.0
    let batteryPct = 100
    if (batteryV >= 3.6) batteryPct = 100
    else if (batteryV >= 3.3) batteryPct = 60 + Math.round((batteryV - 3.3) / 0.3 * 40)
    else if (batteryV >= 3.0) batteryPct = 20 + Math.round((batteryV - 3.0) / 0.3 * 40)
    else batteryPct = Math.max(0, Math.round((batteryV - 2.7) / 0.3 * 20))

    // 健康度 & 状态 (ISO 20816-3 Class II: warn=4.5, crit=11.2)
    // 健康度按连续函数计算，避免阶梯式跳变
    let health = 100
    let status = 'normal'
    if (velRmsComp >= 11.2) {
      health = Math.max(10, Math.round(100 - (velRmsComp - 11.2) * 8))
      status = 'critical'
    } else if (velRmsComp >= 4.5) {
      health = Math.round(100 - (velRmsComp - 4.5) / (11.2 - 4.5) * 70)  // 4.5→100, 11.2→30
      status = 'warning'
    } else if (velRmsComp >= 2.8) {
      health = Math.round(100 - (velRmsComp - 2.8) / (4.5 - 2.8) * 15)  // 2.8→100, 4.5→85
      status = 'normal'
    }

    // 基频估算：feature 包只含 FFT 幅度不含频率，无法准确计算
    // 主频通过单独的 FFT MQTT 消息（含 freq+amp）在 deviceService 中更新
    const mainFreq = 0

    return {
      // --- 前端消费字段 ---
      id: deviceId,
      rms: +velRmsComp.toFixed(2),           // 三轴最大值（ISO 20816 主判据）
      rms_vector: +velRmsVector.toFixed(2),   // 三轴矢量合成 √(x²+y²+z²)
      peak: +(accPeakMag / 1000.0).toFixed(2),
      temp: tempC,
      battery: batteryPct,
      health,
      status,
      freq: mainFreq,
      lastSeen: ts,
      online: true,

      // --- 原始三轴明细 (可选) ---
      vel_rms_x: +velRmsX.toFixed(3),
      vel_rms_y: +velRmsY.toFixed(3),
      vel_rms_z: +velRmsZ.toFixed(3),
      acc_rms_x: +accRmsX.toFixed(2),
      acc_rms_y: +accRmsY.toFixed(2),
      acc_rms_z: +accRmsZ.toFixed(2),
      kurt_x: +kurtX.toFixed(2),
      kurt_y: +kurtY.toFixed(2),
      kurt_z: +kurtZ.toFixed(2),
      acc_peak_mag: +accPeakMag.toFixed(2),
      disp_rms_mag: +dispRmsMag.toFixed(2),

      // --- 采集元数据 ---
      sample_rate: sampleRate,
      duration_ms: durationMs,
      wake_reason: wakeReason,

      // --- 协议元信息 ---
      _protocol: { magic, version, type, node_id: nodeId }
    }
  } catch (e) {
    console.error('[BinaryDecoder] 解析失败:', e.message)
    return null
  }
}

// ===================== 波形解码 =====================
const WAVEFORM_MAGIC = 0x5A5B

/**
 * 解码波形二进制包
 * 格式: [magic(2) + axis(1) + reserved(1) + count(4) + sample_rate(4)] + [float32 samples × count]
 * 总 header = 12 字节
 */
function decodeWaveformPacket(buffer, deviceId) {
  if (!buffer || buffer.length < 12) return null

  const magic = buffer.readUInt16LE(0)
  if (magic !== WAVEFORM_MAGIC) {
    console.error('[BinaryDecoder] 波形 magic 不匹配: 0x' + magic.toString(16))
    return null
  }

  try {
    const axis = buffer.readUInt8(2)
    const count = buffer.readUInt32LE(4)
    const sampleRate = buffer.readFloatLE(8)

    const samples = []
    for (let i = 0; i < count; i++) {
      samples.push(buffer.readFloatLE(12 + i * 4))
    }

    return {
      sensorId: deviceId,
      axis,           // 0=X, 1=Y, 2=Z
      sampleRate,
      count,
      timestamp: Date.now(),
      samples
    }
  } catch (e) {
    console.error('[BinaryDecoder] 波形解码失败:', e.message)
    return null
  }
}

// ===================== FFT 解码 =====================
const FFT_MAGIC = 0x5A5C

/**
 * 解码 FFT 二进制包
 * 格式: [magic(2) + axis(1) + reserved(1) + count(4)] + [freq(4) + amp(4)] × count
 * 总 header = 8 字节
 */
function decodeFFTPacket(buffer, deviceId) {
  if (!buffer || buffer.length < 8) return null

  const magic = buffer.readUInt16LE(0)
  if (magic !== FFT_MAGIC) {
    console.error('[BinaryDecoder] FFT magic 不匹配: 0x' + magic.toString(16))
    return null
  }

  try {
    const axis = buffer.readUInt8(2)
    const count = buffer.readUInt32LE(4)

    const peaks = []
    for (let i = 0; i < count; i++) {
      const offset = 8 + i * 8
      peaks.push({
        freq: buffer.readFloatLE(offset),
        amp: buffer.readFloatLE(offset + 4)
      })
    }

    return {
      sensorId: deviceId,
      axis,           // 0=X, 1=Y, 2=Z
      count,
      timestamp: Date.now(),
      peaks
    }
  } catch (e) {
    console.error('[BinaryDecoder] FFT 解码失败:', e.message)
    return null
  }
}

module.exports = { decodeFeaturePacket, decodeWaveformPacket, decodeFFTPacket, FEAT_MAGIC, FEAT_PACKET_SIZE }
