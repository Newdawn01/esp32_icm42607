<template>
  <div ref="chartRef" class="chart-container"></div>
</template>

<script setup>
import { ref, onMounted, onUnmounted, watch, nextTick } from 'vue'
import * as echarts from 'echarts'

const props = defineProps({
  points: { type: Array, default: () => [] },
  height: { type: String, default: '220px' },
  showPeak: { type: Boolean, default: true }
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

function formatDate(ts) {
  if (!ts || !Number.isFinite(ts)) return ''
  const d = new Date(ts)
  return `${(d.getMonth()+1)}/${d.getDate()}`
}

function updateChart() {
  if (!chart) return
  if (!props.points?.length) {
    chart.clear()
    return
  }
  // 过滤无效数据点（支持两种格式：{ts,rms,peak} 和 {t,v}）
  const valid = props.points.filter(p => p && (
    (typeof p.ts === 'number' && Number.isFinite(p.ts)) ||
    (typeof p.t === 'number' && Number.isFinite(p.t))
  ))
  if (valid.length === 0) {
    chart.clear()
    return
  }
  const dates = valid.map(p => formatDate(p.ts ?? p.t))
  const rmsData = valid.map(p => {
    const v = p.rms ?? p.v
    return typeof v === 'number' && Number.isFinite(v) ? v : 0
  })
  const peakData = valid.map(p => {
    const v = p.peak
    return typeof v === 'number' && Number.isFinite(v) ? v : 0
  })
  const brand = '#2563eb'
  const orange = '#f59e0b'
  const borderDiv = '#e5e7eb'
  const textSec = '#64748b'

  const series = [
    {
      name: 'RMS',
      type: 'line',
      data: rmsData,
      smooth: true,
      symbol: 'none',
      lineStyle: { color: brand, width: 2 },
      areaStyle: {
        color: new echarts.graphic.LinearGradient(0, 0, 0, 1, [
          { offset: 0, color: brand + '25' },
          { offset: 1, color: brand + '05' }
        ])
      }
    }
  ]

  if (props.showPeak) {
    series.push({
      name: 'Peak',
      type: 'line',
      data: peakData,
      smooth: true,
      symbol: 'none',
      lineStyle: { color: orange, width: 1.5, type: 'dashed' }
    })
  }
  chart.setOption({
    grid: { left: 44, right: 16, top: props.showPeak ? 28 : 16, bottom: 32 },
    tooltip: {
      trigger: 'axis',
      backgroundColor: 'rgba(15,23,42,0.92)',
      borderWidth: 0,
      textStyle: { color: '#fff', fontSize: 12 },
      padding: [8, 12]
    },
    legend: props.showPeak ? {
      top: 0,
      right: 0,
      textStyle: { fontSize: 11, color: textSec },
      itemWidth: 16,
      itemHeight: 2
    } : undefined,
    xAxis: {
      type: 'category',
      data: dates,
      axisLabel: { fontSize: 10, color: textSec, interval: Math.max(0, Math.floor(dates.length / 7)) },
      axisLine: { lineStyle: { color: borderDiv } },
      axisTick: { show: false }
    },
    yAxis: {
      type: 'value',
      axisLabel: { fontSize: 10, color: textSec },
      splitLine: { lineStyle: { color: borderDiv, type: 'dashed' } },
      axisLine: { show: false },
      axisTick: { show: false }
    },
    series
  }, true)
}

watch(() => props.points, () => updateChart(), { deep: true })
watch(() => props.showPeak, () => updateChart())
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
.chart-container {
  width: 100%;
  height: v-bind(height);
}
</style>
