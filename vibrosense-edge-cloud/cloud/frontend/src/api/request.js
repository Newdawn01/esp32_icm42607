import axios from 'axios'
import { ElMessage } from 'element-plus'
import router from '@/router'

const request = axios.create({
  baseURL: '/api',
  timeout: 15000
})

// Simple localized error messages (avoid circular imports with i18n module)
function errMsg(zh, en) {
  const lang = localStorage.getItem('vibrosense_lang') || 'zh'
  return lang === 'en' ? en : zh
}

// ── 数据模型标准化 ──
// 后端数据模型与前端组件期望的格式可能不同，在此做适配映射

/**
 * 将后端传感器对象标准化为前端组件格式
 * - name: 字符串 → {zh, en} 双语对象
 * - location: 字符串 → loc: {zh, en} 双语对象
 * - 添加 isoClass 字段
 */
function normalizeSensor(s) {
  if (!s || typeof s !== 'object') return s
  // name: 字符串 → {zh, en}
  if (typeof s.name === 'string') {
    s.name = { zh: s.name, en: s.name }
  }
  // location → loc
  if (s.location && !s.loc) {
    s.loc = { zh: s.location, en: s.location }
    delete s.location
  }
  // loc 如果是字符串也转对象
  if (typeof s.loc === 'string') {
    s.loc = { zh: s.loc, en: s.loc }
  }
  // isoClass 根据 RMS 推断
  if (s.rms != null && !s.isoClass) {
    if (s.rms < 1.8) s.isoClass = 'I'
    else if (s.rms < 4.5) s.isoClass = 'II'
    else if (s.rms < 11.2) s.isoClass = 'III'
    else s.isoClass = 'IV'
  }
  return s
}

/**
 * 将后端告警对象标准化为前端组件格式
 * - 后端同时有 sensorId + sensor(name)，前端只需要 sensor(id)
 */
function normalizeAlert(a) {
  if (!a || typeof a !== 'object') return a
  if (a.sensorId && !a.sensor) {
    a.sensor = a.sensorId
  }
  return a
}

function normalizeResponseData(data) {
  if (Array.isArray(data)) {
    return data.map(normalizeSensor)
  }
  if (data && typeof data === 'object') {
    // 传感器列表: { total, list }
    if (data.list && Array.isArray(data.list)) {
      data.list = data.list.map(normalizeSensor)
    }
    // 单个传感器对象
    if (data.id && data.rms != null) {
      data = normalizeSensor(data)
    }
    // 告警列表
    if (data.list && data.list.length > 0 && data.list[0].sev) {
      data.list = data.list.map(normalizeAlert)
    }
  }
  return data
}

// Request interceptor - add auth token
request.interceptors.request.use(
  config => {
    const token = localStorage.getItem('vibrosense_token')
    if (token) {
      config.headers.Authorization = `Bearer ${token}`
    }
    return config
  },
  error => Promise.reject(error)
)

// Response interceptor - handle errors & normalize data model
request.interceptors.response.use(
  response => {
    const { code, message, data } = response.data
    if (code === 0) {
      return normalizeResponseData(data)
    }
    ElMessage.error(message || errMsg('请求失败', 'Request failed'))
    return Promise.reject(new Error(message))
  },
  error => {
    if (error.response?.status === 401) {
      // Properly clear auth state through store instead of direct localStorage manipulation
      // Dynamically import to avoid circular dependency
      import('@/stores/auth').then(({ useAuthStore }) => {
        const auth = useAuthStore()
        auth.logout()
      })
      router.push('/login').catch(() => {})
      ElMessage.error(errMsg('登录已过期，请重新登录', 'Session expired, please login again'))
    } else if (error.response?.status === 503) {
      ElMessage.warning(errMsg('传感器设备离线', 'Sensor device is offline'))
    } else if (error.response?.status >= 500) {
      ElMessage.error(errMsg('服务器错误，请稍后再试', 'Server error, please try again later'))
    } else if (error.code === 'ECONNABORTED') {
      ElMessage.error(errMsg('请求超时，请检查网络', 'Request timeout, please check your network'))
    } else if (!error.response) {
      ElMessage.error(errMsg('网络错误，请检查连接', 'Network error, please check your connection'))
    } else {
      ElMessage.error(error.response?.data?.message || error.message || errMsg('请求失败', 'Request failed'))
    }
    return Promise.reject(error)
  }
)

export default request
