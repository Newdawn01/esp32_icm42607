<template>
  <div ref="chartRef" class="chart-container"></div>
</template>

<script setup>
import { ref, onMounted, onUnmounted, watch, nextTick } from 'vue'
import * as echarts from 'echarts'
import { useI18n } from '@/utils/i18n'

const props = defineProps({
  fftData: { type: Object, default: null },
  selectedAxis: { type: String, default: 'all' }, // 'all' | 'x' | 'y' | 'z'
  height: { type: String, default: '260px' }
})

const { t, lang } = useI18n()
const chartRef = ref(null)
let chart = null
let resizeObserver = null
let initRetryTimer = null

const axisColors = { x: '#ef4444', y: '#22c55e', z: '#3b82f6' }
const axisNames = { x: 'X', y: 'Y', z: 'Z' }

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

function filterValidBins(bins) {
  if (!bins) return []
  return bins.filter(b => b && typeof b.freq === 'number' && typeof b.amp === 'number' && Number.isFinite(b.amp))
}

function filterValidPeaks(peaks) {
  if (!peaks) return []
  return peaks.filter(p => p && typeof p.freq === 'number' && typeof p.amp === 'number' && Number.isFinite(p.amp))
}

function updateChart() {
  if (!chart) return

  const borderDiv = '#e5e7eb'
  const textSec = '#64748b'
  const danger = '#ef4444'

  // 检查是否有三轴数据
  const hasAxes = props.fftData?.axes &&
    (props.fftData.axes.x?.bins?.length || props.fftData.axes.y?.bins?.length || props.fftData.axes.z?.bins?.length)

  if (hasAxes) {
    // 确定要显示的轴
    let showAxes
    if (props.selectedAxis === 'all') {
      showAxes = ['x', 'y', 'z']
    } else {
      showAxes = [props.selectedAxis]
    }

    const isMultiAxis = showAxes.length > 1

    if (isMultiAxis) {
      // 三轴 FFT 叠加显示
      const series = []
      for (const ax of showAxes) {
        const axisData = props.fftData.axes[ax]
        if (!axisData?.bins?.length) continue
        const bins = filterValidBins(axisData.bins)
        if (bins.length === 0) continue
        const peaks = filterValidPeaks(axisData.peaks)
        const peakFreqs = peaks.map(p => p.freq)

        const barData = bins.map(b => ({
          value: [b.freq, b.amp],
          itemStyle: { color: peakFreqs.some(pf => Math.abs(b.freq - pf) < 2) ? axisColors[ax] : axisColors[ax] + '80' }
        }))

        series.push({
          name: axisNames[ax],
          type: 'bar',
          data: barData,
          barWidth: '40%',
          barGap: '5%',
          animation: false
        })

        // 峰值标记点
        if (peaks.length > 0) {
          series.push({
            name: `${axisNames[ax]} 峰值`,
            type: 'scatter',
            data: peaks.map(p => ({
              value: [p.freq, p.amp],
              cause: p.cause
            })),
            symbolSize: 8,
            itemStyle: { color: axisColors[ax], borderColor: '#fff', borderWidth: 2 },
            z: 10,
            silent: false
          })
        }
      }

      if (series.length === 0) { chart.clear(); return }

      chart.setOption({
        grid: { left: 48, right: 16, top: 30, bottom: 36 },
        legend: {
          top: 0, right: 10,
          textStyle: { fontSize: 10, color: textSec },
          itemWidth: 12, itemHeight: 8
        },
        tooltip: {
          trigger: 'item',
          backgroundColor: 'rgba(15,23,42,0.92)',
          borderWidth: 0,
          textStyle: { color: '#fff', fontSize: 12 },
          padding: [8, 12],
          formatter: (p) => {
            if (!p || !p.data) return ''
            const [fx, fy] = p.data.value || [0, 0]
            const xv = typeof fx === 'number' && Number.isFinite(fx) ? fx : 0
            const yv = typeof fy === 'number' && Number.isFinite(fy) ? fy : 0
            const cause = p.data.cause
            let causeText = ''
            if (cause) {
              const currentLang = lang.value
              causeText = `<br/><span style="color:#fca5a5">${cause[currentLang] || cause.en || cause}</span>`
            }
            return `${p.seriesName}<br/>${xv.toFixed(1)} Hz<br/>${yv.toFixed(2)} mm/s${causeText}`
          }
        },
        xAxis: {
          type: 'value',
          min: 0,
          max: 200,
          name: 'Hz',
          nameTextStyle: { fontSize: 11, color: textSec, padding: [0, 0, 0, -20] },
          nameLocation: 'end',
          axisLabel: { fontSize: 10, color: textSec },
          splitLine: { lineStyle: { color: borderDiv, type: 'dashed' } },
          axisLine: { lineStyle: { color: borderDiv } },
          axisTick: { show: false }
        },
        yAxis: {
          type: 'value',
          name: 'mm/s',
          nameTextStyle: { fontSize: 11, color: textSec },
          axisLabel: { fontSize: 10, color: textSec },
          splitLine: { lineStyle: { color: borderDiv, type: 'dashed' } },
          axisLine: { show: false },
          axisTick: { show: false }
        },
        series
      }, true)
    } else {
      // 单轴 FFT 显示
      const ax = showAxes[0]
      const axisData = props.fftData.axes[ax]
      if (!axisData?.bins?.length) { chart.clear(); return }
      const bins = filterValidBins(axisData.bins)
      if (bins.length === 0) { chart.clear(); return }
      const peaks = filterValidPeaks(axisData.peaks)
      const color = axisColors[ax]
      const peakFreqs = peaks.map(p => p.freq)

      const barData = bins.map(b => ({
        value: [b.freq, b.amp],
        itemStyle: { color: peakFreqs.some(pf => Math.abs(b.freq - pf) < 2) ? danger : color }
      }))

      const markPointData = peaks.map(p => ({
        value: [p.freq, p.amp],
        cause: p.cause
      }))

      chart.setOption({
        grid: { left: 48, right: 16, top: 16, bottom: 36 },
        tooltip: {
          trigger: 'item',
          backgroundColor: 'rgba(15,23,42,0.92)',
          borderWidth: 0,
          textStyle: { color: '#fff', fontSize: 12 },
          padding: [8, 12],
          formatter: (p) => {
            if (!p || !p.data) return ''
            if (p.seriesType === 'scatter') {
              const cause = p.data.cause
              let causeText = ''
              if (cause) {
                const currentLang = lang.value
                causeText = `<br/><span style="color:#fca5a5">${cause[currentLang] || cause.en || cause}</span>`
              }
              const [x, y] = p.data.value
              const xv = typeof x === 'number' && Number.isFinite(x) ? x : 0
              const yv = typeof y === 'number' && Number.isFinite(y) ? y : 0
              return `${axisNames[ax]}: ${xv.toFixed(1)} Hz<br/>${yv.toFixed(2)} mm/s${causeText}`
            }
            const [fx, fy] = p.value || [0, 0]
            return `${axisNames[ax]}: ${fx} Hz<br/>${(typeof fy === 'number' ? fy : 0).toFixed(2)} mm/s`
          }
        },
        xAxis: {
          type: 'value',
          min: 0,
          max: 200,
          name: 'Hz',
          nameTextStyle: { fontSize: 11, color: textSec, padding: [0, 0, 0, -20] },
          nameLocation: 'end',
          axisLabel: { fontSize: 10, color: textSec },
          splitLine: { lineStyle: { color: borderDiv, type: 'dashed' } },
          axisLine: { lineStyle: { color: borderDiv } },
          axisTick: { show: false }
        },
        yAxis: {
          type: 'value',
          name: 'mm/s',
          nameTextStyle: { fontSize: 11, color: textSec },
          axisLabel: { fontSize: 10, color: textSec },
          splitLine: { lineStyle: { color: borderDiv, type: 'dashed' } },
          axisLine: { show: false },
          axisTick: { show: false }
        },
        series: [
          {
            name: axisNames[ax],
            type: 'bar',
            data: barData,
            barWidth: '60%',
            barGap: '10%',
            animation: false
          },
          {
            name: `${axisNames[ax]} 峰值`,
            type: 'scatter',
            data: markPointData,
            symbolSize: 10,
            itemStyle: { color: danger, borderColor: '#fff', borderWidth: 2 },
            z: 10,
            silent: false
          }
        ]
      }, true)
    }
    return
  }

  // 向后兼容：单轴 FFT 数据（无 axes 结构）
  if (!props.fftData?.bins) {
    chart.clear()
    return
  }
  const bins = filterValidBins(props.fftData.bins)
  if (bins.length === 0) { chart.clear(); return }
  const peaks = filterValidPeaks(props.fftData.peaks)
  const brand = '#2563eb'
  const peakFreqs = peaks.map(p => p.freq)

  const barData = bins.map(b => ({
    value: [b.freq, b.amp],
    itemStyle: { color: peakFreqs.some(pf => Math.abs(b.freq - pf) < 2) ? danger : brand }
  }))

  const markPointData = peaks.map(p => ({
    value: [p.freq, p.amp],
    cause: p.cause
  }))

  chart.setOption({
    grid: { left: 48, right: 16, top: 16, bottom: 36 },
    tooltip: {
      trigger: 'item',
      backgroundColor: 'rgba(15,23,42,0.92)',
      borderWidth: 0,
      textStyle: { color: '#fff', fontSize: 12 },
      padding: [8, 12],
      formatter: (p) => {
        if (!p || !p.data) return ''
        if (p.seriesType === 'scatter') {
          const cause = p.data.cause
          let causeText = ''
          if (cause) {
            const currentLang = lang.value
            causeText = `<br/><span style="color:#fca5a5">${cause[currentLang] || cause.en || cause}</span>`
          }
          const [x, y] = p.data.value
          const xv = typeof x === 'number' && Number.isFinite(x) ? x : 0
          const yv = typeof y === 'number' && Number.isFinite(y) ? y : 0
          return `${xv.toFixed(1)} Hz<br/>${yv.toFixed(2)} mm/s${causeText}`
        }
        const [fx, fy] = p.value || [0, 0]
        return `${fx} Hz<br/>${(typeof fy === 'number' ? fy : 0).toFixed(2)} mm/s`
      }
    },
    xAxis: {
      type: 'value',
      min: 0,
      max: 200,
      name: 'Hz',
      nameTextStyle: { fontSize: 11, color: textSec, padding: [0, 0, 0, -20] },
      nameLocation: 'end',
      axisLabel: { fontSize: 10, color: textSec },
      splitLine: { lineStyle: { color: borderDiv, type: 'dashed' } },
      axisLine: { lineStyle: { color: borderDiv } },
      axisTick: { show: false }
    },
    yAxis: {
      type: 'value',
      name: 'mm/s',
      nameTextStyle: { fontSize: 11, color: textSec },
      axisLabel: { fontSize: 10, color: textSec },
      splitLine: { lineStyle: { color: borderDiv, type: 'dashed' } },
      axisLine: { show: false },
      axisTick: { show: false }
    },
    series: [
      {
        type: 'bar',
        data: barData,
        barWidth: '60%',
        barGap: '10%',
        animation: false
      },
      {
        type: 'scatter',
        data: markPointData,
        symbolSize: 10,
        itemStyle: { color: danger, borderColor: '#fff', borderWidth: 2 },
        z: 10,
        silent: false
      }
    ]
  }, true)
}

watch(() => props.fftData, () => updateChart(), { deep: true })
watch(() => props.selectedAxis, () => updateChart())
watch(() => lang.value, () => updateChart())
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
