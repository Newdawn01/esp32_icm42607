<template>
  <div ref="chartRef" class="gauge-container"></div>
</template>

<script setup>
import { ref, onMounted, onUnmounted, watch, nextTick } from 'vue'
import * as echarts from 'echarts'

const props = defineProps({
  value: { type: Number, default: 0 },
  max: { type: Number, default: 20 },
  warn: { type: Number, default: 4.5 },
  crit: { type: Number, default: 11.2 },
  unit: { type: String, default: 'mm/s' },
  title: { type: String, default: '' },
  height: { type: String, default: '180px' }
})

const chartRef = ref(null)
let chart = null
let resizeObserver = null
let initRetryTimer = null

function safeInit() {
  if (!chartRef.value) return
  const w = chartRef.value.clientWidth
  const h = chartRef.value.clientHeight
  if (w === 0 || h === 0) {
    if (!initRetryTimer) {
      initRetryTimer = setTimeout(() => { initRetryTimer = null; safeInit() }, 50)
    }
    return
  }
  if (!chart) {
    chart = echarts.init(chartRef.value)
    updateChart()
  } else {
    chart.resize()
  }
}

function handleResize() {
  chart?.resize()
}

function getColor(val) {
  if (val >= props.crit) return '#ef4444'
  if (val >= props.warn) return '#f59e0b'
  return '#22c55e'
}

function updateChart() {
  if (!chart) return
  const raw = props.value
  const safeVal = Number.isFinite(raw) ? raw : 0
  const safeMax = Number.isFinite(props.max) && props.max > 0 ? props.max : 20
  const val = Math.min(Math.max(0, safeVal), safeMax)
  const color = getColor(val)

  chart.setOption({
    series: [{
      type: 'gauge',
      startAngle: 210,
      endAngle: -30,
      min: 0,
      max: safeMax,
      radius: '88%',
      center: ['50%', '55%'],
      progress: { show: true, width: 10, roundCap: true, itemStyle: { color } },
      axisLine: { lineStyle: { width: 10, color: [[1, '#e2e8f0']] } },
      pointer: { show: false },
      axisTick: { show: false },
      splitLine: { show: false },
      axisLabel: { show: false },
      title: {
        show: true,
        offsetCenter: [0, '92%'],
        fontSize: 10,
        color: '#94a3b8',
        fontWeight: 500
      },
      detail: {
        valueAnimation: true,
        fontSize: 20,
        fontWeight: 700,
        offsetCenter: [0, '10%'],
        formatter: (v) => (typeof v === 'number' && Number.isFinite(v) ? v.toFixed(1) : '0.0'),
        color: '#0f172a'
      },
      data: [{ value: val, name: props.title || '' }]
    }]
  }, true)
}

watch(() => props.value, () => updateChart())
watch(() => [props.warn, props.crit, props.max, props.title], () => updateChart())
watch(() => props.height, () => nextTick(() => chart?.resize()))

onMounted(() => {
  nextTick(() => {
    safeInit()
    if (chartRef.value && window.ResizeObserver) {
      resizeObserver = new ResizeObserver(() => chart?.resize())
      resizeObserver.observe(chartRef.value)
    }
    window.addEventListener('resize', handleResize)
  })
})

onUnmounted(() => {
  if (initRetryTimer) { clearTimeout(initRetryTimer); initRetryTimer = null }
  window.removeEventListener('resize', handleResize)
  if (resizeObserver) { resizeObserver.disconnect(); resizeObserver = null }
  if (chart) { chart.dispose(); chart = null }
})

defineExpose({ resize: () => chart?.resize() })
</script>

<style scoped>
.gauge-container {
  width: 100%;
  height: v-bind(height);
}
</style>
