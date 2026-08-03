import { defineStore } from 'pinia'
import { ref, computed } from 'vue'
import { loginApi, getMeApi } from '@/api'

export const useAuthStore = defineStore('auth', () => {
  const token = ref(localStorage.getItem('vibrosense_token') || '')
  const user = ref(null)

  const isLoggedIn = computed(() => !!token.value)
  const isAdmin = computed(() => user.value?.role === 'admin')

  async function login(username, password) {
    const data = await loginApi(username, password)
    token.value = data.token
    user.value = data.user
    localStorage.setItem('vibrosense_token', data.token)
    localStorage.setItem('vibrosense_user', JSON.stringify(data.user))
    return data
  }

  function logout() {
    token.value = ''
    user.value = null
    localStorage.removeItem('vibrosense_token')
    localStorage.removeItem('vibrosense_user')
  }

  async function fetchUser() {
    if (token.value && !user.value) {
      try {
        user.value = await getMeApi()
      } catch (e) {
        logout()
      }
    }
  }

  // Restore user from localStorage on init
  const saved = localStorage.getItem('vibrosense_user')
  if (saved && token.value) {
    try { user.value = JSON.parse(saved) } catch(e) {}
  }

  return { token, user, isLoggedIn, isAdmin, login, logout, fetchUser }
})
