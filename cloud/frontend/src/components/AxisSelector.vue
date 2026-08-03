<template>
  <div class="axis-selector" :class="{ disabled }">
    <div class="axis-track" ref="trackRef">
      <!-- 滑块背景 -->
      <div
        class="axis-slider"
        :style="sliderStyle"
      ></div>
      <!-- 四个选项 -->
      <button
        v-for="opt in options"
        :key="opt.value"
        class="axis-option"
        :class="{ active: modelValue === opt.value }"
        :style="opt.value === modelValue ? { color: '#fff' } : {}"
        @click="select(opt.value)"
        @mouseenter="hoverIndex = opt.index"
        @mouseleave="hoverIndex = -1"
      >
        {{ opt.label }}
      </button>
    </div>
  </div>
</template>

<script setup>
import { ref, computed, onMounted, nextTick, watch } from 'vue'

const props = defineProps({
  modelValue: { type: String, default: 'all' }, // 'all' | 'x' | 'y' | 'z'
  disabled: { type: Boolean, default: false }
})

const emit = defineEmits(['update:modelValue'])

const trackRef = ref(null)
const hoverIndex = ref(-1)
const trackWidth = ref(0)

const options = [
  { value: 'all', label: '三轴', index: 0, color: '#6366f1' },
  { value: 'x',   label: 'X',   index: 1, color: '#ef4444' },
  { value: 'y',   label: 'Y',   index: 2, color: '#22c55e' },
  { value: 'z',   label: 'Z',   index: 3, color: '#3b82f6' }
]

const activeIndex = computed(() => {
  const opt = options.find(o => o.value === props.modelValue)
  return opt ? opt.index : 0
})

const sliderStyle = computed(() => {
  const idx = activeIndex.value
  const segmentWidth = 100 / options.length
  return {
    width: `${segmentWidth}%`,
    transform: `translateX(${idx * 100}%)`,
    transition: 'transform 0.3s cubic-bezier(0.4, 0, 0.2, 1)',
    background: `linear-gradient(135deg, ${options[idx].color}, ${options[idx].color}dd)`
  }
})

function select(value) {
  if (props.disabled) return
  emit('update:modelValue', value)
}

onMounted(() => {
  nextTick(() => {
    if (trackRef.value) {
      trackWidth.value = trackRef.value.clientWidth
    }
  })
})
</script>

<style scoped>
.axis-selector {
  display: inline-flex;
  align-items: center;
  user-select: none;
}

.axis-selector.disabled {
  opacity: 0.5;
  pointer-events: none;
}

.axis-track {
  position: relative;
  display: flex;
  background: #f1f5f9;
  border-radius: 10px;
  padding: 3px;
  gap: 0;
  border: 1px solid #e2e8f0;
}

.axis-slider {
  position: absolute;
  top: 3px;
  left: 3px;
  height: calc(100% - 6px);
  border-radius: 8px;
  box-shadow: 0 2px 8px rgba(0, 0, 0, 0.15);
  z-index: 0;
  pointer-events: none;
}

.axis-option {
  position: relative;
  z-index: 1;
  border: none;
  background: transparent;
  padding: 5px 14px;
  font-size: 12px;
  font-weight: 600;
  color: #64748b;
  cursor: pointer;
  border-radius: 8px;
  transition: color 0.2s ease;
  min-width: 42px;
  white-space: nowrap;
}

.axis-option:hover:not(.active) {
  color: #334155;
}

.axis-option.active {
  color: #fff;
}
</style>
