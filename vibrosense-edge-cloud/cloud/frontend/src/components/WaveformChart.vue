<template>
  <div ref="chartRef" class="chart-container"></div>
</template>

<script setup>
import { ref, onMounted, onUnmounted, watch, nextTick } from 'vue'
import * as echarts from 'echarts'
import { useI18n } from '@/utils/i18n'

const props = defineProps({
  points: { type: Array, default: () => [] },
  axes: { type: Object, default: null },  // 三轴数据: {x: {points, sampleRate}, y: {...}, z: {...}}
  selectedAxis: { type: String, default: 'all' }, // 'all' | 'x' | 'y' | 'z'
  status: { type: String, default: 'normal' },
  sampleRate: { type: Number, default: 100 },
  height: { type: String, default: '200px' }
})

const { t, lang } = useI18n()
const chartRef = ref(null)
let chart = null
let resizeObserver = null
let initRetryTimer = null

const axisColors = { x: '#ef4444', y: '#22c55e', z: '#3b82f6' }
const axisNames = { x: 'X', y: 'Y', z: 'Z' }

function getColor(status) {
  return status === 'critical' ? '#ef4444' : status === 'warning' ? '#f59e0b' : '#2563eb'
}

function safeInit() {
  if (!chartRef.value) return
  const w = chartRef.value.clientWidth
  const h = chartRef.value.clientHeight
  if (w === 0 || h === 0) {
    if (!initRetryTimer) {
      initRetryTimer = setTimeout(() => {
        initRetryTimer = null
        safeInit()
      }, 50)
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

function updateChart() {
  if (!chart) return

  // 三轴数据存在时，根据 selectedAxis 决定显示哪些轴
  if (props.axes && (props.axes.x?.points?.length || props.axes.y?.points?.length || props.axes.z?.points?.length)) {
    // 确定要显示的轴列表
    let showAxes
    if (props.selectedAxis === 'all') {
      showAxes = ['x', 'y', 'z']
    } else {
      showAxes = [props.selectedAxis]
    }

    const sr = Number.isFinite(props.sampleRate) && props.sampleRate > 0 ? props.sampleRate :
               (props.axes.x?.sampleRate || props.axes.y?.sampleRate || props.axes.z?.sampleRate || 100)
    // 获取参考点用于X轴数据
    const refAxis = showAxes.find(ax => props.axes[ax]?.points?.length) || 'x'
    const refPoints = props.axes[refAxis]?.points || []
    const n = refPoints.length
    if (n === 0) { chart.clear(); return }
    const xData = refPoints.map((_, i) => ((i / sr) * 1000).toFixed(0))
    const unitMgs = 'mg'

    const isMultiAxis = showAxes.length > 1

    if (isMultiAxis) {
      // 三轴模式：各使用独立Y轴
      const yAxis = []
      const series = []
      let axisIdx = 0
      for (const ax of showAxes) {
        const pts = props.axes[ax]?.points
        if (pts && pts.length > 0) {
          const validPts = pts.filter(v => typeof v === 'number' && Number.isFinite(v))
          yAxis.push({
            type: 'value',
            scale: true,
            name: axisNames[ax],
            nameTextStyle: { fontSize: 10, color: axisColors[ax] },
            position: axisIdx === 0 ? 'left' : 'right',
            offset: axisIdx === 2 ? 40 : (axisIdx === 1 ? 0 : 0),
            axisLabel: { fontSize: 9, color: axisColors[ax] },
            splitLine: { show: axisIdx === 0, lineStyle: { color: '#f1f5f9', type: 'dashed' } },
            axisLine: { show: true, lineStyle: { color: axisColors[ax] } },
            axisTick: { show: false }
          })
          series.push({
            name: axisNames[ax],
            type: 'line',
            yAxisIndex: axisIdx,
            data: validPts,
            smooth: false,
            symbol: 'none',
            lineStyle: { color: axisColors[ax], width: 1 },
            animation: false
          })
          axisIdx++
        }
      }

      chart.setOption({
        grid: { left: 48, right: 80, top: 30, bottom: 32 },
        legend: {
          top: 0, right: 10,
          textStyle: { fontSize: 10, color: '#64748b' },
          itemWidth: 12, itemHeight: 8
        },
        tooltip: {
          trigger: 'axis',
          backgroundColor: 'rgba(15,23,42,0.92)',
          borderWidth: 0,
          textStyle: { color: '#fff', fontSize: 12 },
          formatter: (params) => {
            if (!params?.length) return ''
            let html = `${params[0].axisValue} ms`
            for (const p of params) {
              const v = typeof p.value === 'number' && Number.isFinite(p.value) ? p.value : 0
              html += `<br/><span style="color:${p.color}">●</span> ${p.seriesName}: ${v.toFixed(3)} ${unitMgs}`
            }
            return html
          }
        },
        xAxis: {
          type: 'category',
          data: xData,
          name: 'ms',
          nameTextStyle: { fontSize: 10, color: '#94a3b8' },
          nameGap: 2,
          axisLabel: { fontSize: 10, color: '#94a3b8', interval: Math.floor(n / 8) },
          axisLine: { lineStyle: { color: '#e2e8f0' } },
          axisTick: { show: false }
        },
        yAxis,
        series
      }, true)
    } else {
      // 单轴模式（从三轴数据中选取一个轴）
      const ax = showAxes[0]
      const pts = props.axes[ax]?.points
      if (!pts || pts.length === 0) { chart.clear(); return }
      const validPts = pts.filter(v => typeof v === 'number' && Number.isFinite(v))
      if (validPts.length === 0) { chart.clear(); return }
      const color = axisColors[ax]

      chart.setOption({
        grid: { left: 48, right: 16, top: 16, bottom: 32 },
        tooltip: {
          trigger: 'axis',
          backgroundColor: 'rgba(15,23,42,0.92)',
          borderWidth: 0,
          textStyle: { color: '#fff', fontSize: 12 },
          formatter: (params) => {
            const p = params?.[0]
            if (!p) return ''
            const v = typeof p.value === 'number' && Number.isFinite(p.value) ? p.value : 0
            return `${p.axisValue} ms<br/><span style="color:${color}">●</span> ${axisNames[ax]}: ${v.toFixed(3)} ${unitMgs}`
          }
        },
        xAxis: {
          type: 'category',
          data: xData,
          name: 'ms',
          nameTextStyle: { fontSize: 10, color: '#94a3b8' },
          nameGap: 2,
          axisLabel: { fontSize: 10, color: '#94a3b8', interval: Math.floor(n / 8) },
          axisLine: { lineStyle: { color: '#e2e8f0' } },
          axisTick: { show: false }
        },
        yAxis: {
          type: 'value',
          scale: true,
          name: `${axisNames[ax]} (${unitMgs})`,
          nameTextStyle: { fontSize: 10, color },
          axisLabel: { fontSize: 10, color },
          splitLine: { lineStyle: { color: '#f1f5f9', type: 'dashed' } },
          axisLine: { show: true, lineStyle: { color } },
          axisTick: { show: false }
        },
        series: [{
          name: axisNames[ax],
          type: 'line',
          data: validPts,
          smooth: true,
          symbol: 'none',
          lineStyle: { color, width: 1.5 },
          areaStyle: {
            color: new echarts.graphic.LinearGradient(0, 0, 0, 1, [
              { offset: 0, color: color + '30' },
              { offset: 1, color: color + '05' }
            ])
          },
          animation: false
        }]
      }, true)
    }
    return
  }

  // 单轴模式（向后兼容，无 axes 数据时用 points）
  if (!props.points?.length) {
    chart.clear()
    return
  }
  const validPoints = props.points.filter(v => typeof v === 'number' && Number.isFinite(v))
  if (validPoints.length === 0) {
    chart.clear()
    return
  }
  const n = validPoints.length
  const sr = Number.isFinite(props.sampleRate) && props.sampleRate > 0 ? props.sampleRate : 100
  const color = getColor(props.status)
  const xData = validPoints.map((_, i) => ((i / sr) * 1000).toFixed(0))
  const unitMms = t('unit_mms')

  chart.setOption({
    grid: { left: 48, right: 16, top: 16, bottom: 32 },
    tooltip: {
      trigger: 'axis',
      backgroundColor: 'rgba(15,23,42,0.92)',
      borderWidth: 0,
      textStyle: { color: '#fff', fontSize: 12 },
      formatter: (params) => {
        const p = params?.[0]
        if (!p) return ''
        const v = typeof p.value === 'number' && Number.isFinite(p.value) ? p.value : 0
        return `${p.axisValue} ms<br/>${v.toFixed(3)} ${unitMms}`
      }
    },
    xAxis: {
      type: 'category',
      data: xData,
      name: 'ms',
      nameTextStyle: { fontSize: 10, color: '#94a3b8' },
      nameGap: 2,
      axisLabel: { fontSize: 10, color: '#94a3b8', interval: Math.floor(n / 8) },
      axisLine: { lineStyle: { color: '#e2e8f0' } },
      axisTick: { show: false }
    },
    yAxis: {
      type: 'value',
      scale: true,
      name: unitMms,
      nameTextStyle: { fontSize: 10, color: '#94a3b8' },
      axisLabel: { fontSize: 10, color: '#94a3b8' },
      splitLine: { lineStyle: { color: '#f1f5f9', type: 'dashed' } },
      axisLine: { show: false },
      axisTick: { show: false }
    },
    series: [{
      type: 'line',
      data: validPoints,
      smooth: true,
      symbol: 'none',
      lineStyle: { color, width: 1.5 },
      areaStyle: {
        color: new echarts.graphic.LinearGradient(0, 0, 0, 1, [
          { offset: 0, color: color + '30' },
          { offset: 1, color: color + '05' }
        ])
      },
      animation: false
    }]
  }, true)
}

watch(() => props.points, () => updateChart(), { deep: true })
watch(() => props.axes, () => updateChart(), { deep: true })
watch(() => props.selectedAxis, () => updateChart())
watch(() => props.status, () => updateChart())
watch(() => props.sampleRate, () => updateChart())
watch(() => lang.value, () => updateChart())
watch(() => props.height, () => nextTick(() => chart?.resize()))

onMounted(() => {
  nextTick(() => {
    safeInit()
    if (chartRef.value && window.ResizeObserver) {
      resizeObserver = new ResizeObserver(() => {
        chart?.resize()
      })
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
