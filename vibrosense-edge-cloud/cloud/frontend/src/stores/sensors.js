import { defineStore } from 'pinia'
import { ref } from 'vue'
import { getSensorsApi, getDashboardApi, getSensorDetailApi, getWaveformApi, getFFTApi, getHistoryApi } from '@/api'

export const useSensorStore = defineStore('sensors', () => {
  const sensors = ref([])
  const dashboard = ref(null)
  const selectedId = ref(null)
  const loading = ref(false)
  const timeRange = ref('7d')

  const selectedSensor = ref(null)
  const waveform = ref(null)
  const fftData = ref(null)
  const history = ref(null)

  async function fetchSensors() {
    loading.value = true
    try {
      const data = await getSensorsApi()
      sensors.value = data.list
      if (!selectedId.value && data.list.length > 0) {
        selectedId.value = data.list[0].id
      }
    } catch (e) {
      console.error('Failed to fetch sensors:', e)
    } finally {
      loading.value = false
    }
  }

  async function fetchDashboard() {
    try {
      dashboard.value = await getDashboardApi()
    } catch (e) {
      console.error('Failed to fetch dashboard:', e)
    }
  }

  async function selectSensor(id) {
    // 切换传感器时先清空旧数据，避免残留显示
    selectedId.value = id
    selectedSensor.value = null
    waveform.value = null
    fftData.value = null
    history.value = null
    try {
      // 同时获取详情、历史、波形和FFT
      // Socket.IO 实时推送会后续更新这些数据
      await Promise.all([
        fetchDetail(id),
        fetchHistory(id),
        fetchWaveform(id),
        fetchFFT(id)
      ])
    } catch (e) {
      console.error('Failed to select sensor:', e)
    }
  }

  async function fetchDetail(id) {
    try {
      selectedSensor.value = await getSensorDetailApi(id)
    } catch (e) {
      // Fallback: find from local list
      const found = sensors.value.find(s => s.id === id)
      selectedSensor.value = found || null
    }
  }

  async function fetchWaveform(id) {
    try {
      waveform.value = await getWaveformApi(id, 400)
    } catch (e) {
      console.error('Failed to fetch waveform:', e)
      waveform.value = null
    }
  }

  async function fetchFFT(id) {
    try {
      fftData.value = await getFFTApi(id)
    } catch (e) {
      console.error('Failed to fetch FFT:', e)
      fftData.value = null
    }
  }

  async function fetchHistory(id, range) {
    if (range) timeRange.value = range
    try {
      history.value = await getHistoryApi(id, timeRange.value)
    } catch (e) {
      console.error('Failed to fetch history:', e)
      history.value = null
    }
  }

  function updateSensorData(data) {
    // Called by WebSocket to update sensor in real-time
    const idx = sensors.value.findIndex(s => s.id === data.id)
    if (idx >= 0) {
      sensors.value[idx] = { ...sensors.value[idx], ...data }
    }
    if (selectedId.value === data.id && selectedSensor.value) {
      selectedSensor.value = { ...selectedSensor.value, ...data }
    }
  }

  function patchSensorLive(id, patch) {
    // Used by real-time simulation to update specific fields without full replacement
    const idx = sensors.value.findIndex(s => s.id === id)
    if (idx >= 0) {
      Object.assign(sensors.value[idx], patch)
    }
    if (selectedId.value === id && selectedSensor.value) {
      Object.assign(selectedSensor.value, patch)
    }
  }

  // 实时波形/FFT 数据（通过 Socket.IO 接收，不通过 API）
  function setWaveform(sensorId, data) {
    if (selectedId.value === sensorId) {
      waveform.value = data
    }
  }

  function setFFT(sensorId, data) {
    if (selectedId.value === sensorId) {
      fftData.value = data
    }
  }

  return {
    sensors, dashboard, selectedId, selectedSensor, waveform, fftData, history,
    loading, timeRange,
    fetchSensors, fetchDashboard, selectSensor, fetchWaveform, fetchFFT,
    fetchHistory, updateSensorData, patchSensorLive, setWaveform, setFFT
  }
})
