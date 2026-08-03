import { defineStore } from 'pinia'
import { ref } from 'vue'
import { getAlertsApi, acknowledgeAlertApi } from '@/api'

export const useAlertStore = defineStore('alerts', () => {
  const alerts = ref([])
  const unacknowledged = ref(0)
  const filter = ref('all')
  const search = ref('')
  const loading = ref(false)

  async function fetchAlerts() {
    loading.value = true
    try {
      const data = await getAlertsApi({ severity: filter.value, search: search.value })
      alerts.value = data.list
      unacknowledged.value = data.unacknowledged
    } catch (e) {
      console.error('Failed to fetch alerts:', e)
    } finally {
      loading.value = false
    }
  }

  async function acknowledge(id) {
    try {
      await acknowledgeAlertApi(id)
      const alert = alerts.value.find(a => a.id === id)
      if (alert && !alert.acknowledged) {
        alert.acknowledged = true
        unacknowledged.value = Math.max(0, unacknowledged.value - 1)
      }
    } catch (e) {
      console.error('Failed to acknowledge alert:', e)
    }
  }

  function addAlert(alert) {
    alerts.value.unshift(alert)
    unacknowledged.value++
  }

  return {
    alerts, unacknowledged, filter, search, loading,
    fetchAlerts, acknowledge, addAlert
  }
})
