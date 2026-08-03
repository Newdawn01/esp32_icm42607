<template>
  <div class="login-page">
    <div class="login-card">
      <div class="login-header">
        <div class="login-logo">
          <el-icon :size="32" color="#2563eb"><Monitor /></el-icon>
        </div>
        <h1>{{ t('app_name') }}</h1>
        <p class="login-subtitle">{{ t('app_subtitle') }}</p>
      </div>

      <el-form
        ref="formRef"
        :model="form"
        :rules="rules"
        class="login-form"
        @keyup.enter="handleLogin"
      >
        <el-form-item prop="username">
          <el-input
            v-model="form.username"
            :placeholder="t('username')"
            size="large"
            prefix-icon="User"
          />
        </el-form-item>
        <el-form-item prop="password">
          <el-input
            v-model="form.password"
            type="password"
            :placeholder="t('password')"
            size="large"
            prefix-icon="Lock"
            show-password
          />
        </el-form-item>
        <el-form-item>
          <el-button
            type="primary"
            size="large"
            class="login-btn"
            :loading="loading"
            @click="handleLogin"
          >
            {{ t('login_btn') }}
          </el-button>
        </el-form-item>
      </el-form>

      <div v-if="isDevBuild" class="login-hint">
        <el-text type="info" size="small">{{ t('demo_hint') }}</el-text>
      </div>

      <div class="login-lang">
        <el-button text size="small" :type="lang === 'zh' ? 'primary' : ''" @click="switchLang('zh')">中文</el-button>
        <el-text type="info" size="small">|</el-text>
        <el-button text size="small" :type="lang === 'en' ? 'primary' : ''" @click="switchLang('en')">English</el-button>
      </div>
    </div>

    <div class="login-bg-decoration">
      <div class="pulse-ring"></div>
      <div class="pulse-ring delay-1"></div>
      <div class="pulse-ring delay-2"></div>
    </div>
  </div>
</template>

<script setup>
import { ref, reactive, computed } from 'vue'
import { useRouter } from 'vue-router'
import { ElMessage } from 'element-plus'
import { Monitor } from '@element-plus/icons-vue'
import { useAuthStore } from '@/stores/auth'
import { useSettingsStore } from '@/stores/settings'
import { useI18n } from '@/utils/i18n'

const { t } = useI18n()
const router = useRouter()
const auth = useAuthStore()
const settingsStore = useSettingsStore()

const lang = computed(() => settingsStore.lang)
const isDevBuild = import.meta.env.DEV
const formRef = ref(null)
const loading = ref(false)
  const form = reactive({ username: '', password: '' })

const rules = computed(() => ({
  username: [{ required: true, message: t('username_required'), trigger: 'blur' }],
  password: [{ required: true, message: t('password_required'), trigger: 'blur' }]
}))

async function handleLogin() {
  const valid = await formRef.value.validate().catch(() => false)
  if (!valid) return
  loading.value = true
  try {
    await auth.login(form.username, form.password)
    ElMessage.success(t('login_success'))
    router.push('/dashboard')
  } catch (e) {
    ElMessage.error(t('login_failed'))
  } finally {
    loading.value = false
  }
}

function switchLang(l) {
  settingsStore.switchLanguage(l)
}
</script>

<style scoped>
.login-page {
  min-height: 100vh;
  display: flex;
  align-items: center;
  justify-content: center;
  background: linear-gradient(135deg, #0f172a 0%, #1e3a5f 50%, #0f172a 100%);
  position: relative;
  overflow: hidden;
}

.login-card {
  width: 400px;
  padding: 40px;
  background: rgba(255, 255, 255, 0.98);
  border-radius: 16px;
  box-shadow: 0 25px 50px rgba(0, 0, 0, 0.3);
  position: relative;
  z-index: 10;
}

.login-header {
  text-align: center;
  margin-bottom: 32px;
}

.login-logo {
  width: 64px;
  height: 64px;
  background: linear-gradient(135deg, #2563eb, #1d4ed8);
  border-radius: 16px;
  display: flex;
  align-items: center;
  justify-content: center;
  margin: 0 auto 16px;
  box-shadow: 0 8px 24px rgba(37, 99, 235, 0.3);
}

.login-header h1 {
  font-size: 24px;
  font-weight: 700;
  color: #0f172a;
  letter-spacing: -0.02em;
}

.login-subtitle {
  font-size: 13px;
  color: #94a3b8;
  margin-top: 4px;
}

.login-form {
  margin-top: 8px;
}

.login-form :deep(.el-input__wrapper) {
  border-radius: 8px;
}

.login-btn {
  width: 100%;
  border-radius: 8px;
  font-weight: 600;
  height: 44px;
  font-size: 15px;
}

.login-hint {
  text-align: center;
  margin-top: 8px;
}

.login-lang {
  display: flex;
  align-items: center;
  justify-content: center;
  gap: 8px;
  margin-top: 20px;
  padding-top: 16px;
  border-top: 1px solid #f1f5f9;
}

/* Background pulse animation */
.login-bg-decoration {
  position: absolute;
  top: 50%;
  left: 50%;
  transform: translate(-50%, -50%);
  pointer-events: none;
}

.pulse-ring {
  position: absolute;
  width: 300px;
  height: 300px;
  border: 2px solid rgba(37, 99, 235, 0.15);
  border-radius: 50%;
  top: 50%;
  left: 50%;
  transform: translate(-50%, -50%);
  animation: pulse 4s ease-out infinite;
}

.pulse-ring.delay-1 { animation-delay: 1.3s; }
.pulse-ring.delay-2 { animation-delay: 2.6s; }

@keyframes pulse {
  0% { width: 200px; height: 200px; opacity: 0.6; }
  100% { width: 800px; height: 800px; opacity: 0; }
}
</style>
