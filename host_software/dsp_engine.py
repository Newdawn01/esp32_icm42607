import numpy as np
from scipy import signal
from scipy.fft import fft, fftfreq


class DSPEngine:
    """
    上位机全能 DSP 引擎
    当 ESP32 切换为专家模式（狂发波形）时，
    上位机的这个引擎接管所有计算。
    """

    @staticmethod
    def compute_features(raw_data, sensitivity):
        """
        与 ESP32 端 EdgeDSP 完全对齐的特征计算
        raw_data: int16 numpy 数组
        sensitivity: 灵敏度 (g/LSB)
        """
        g_data = raw_data.astype(np.float32) * sensitivity
        mean = np.mean(g_data)
        demeaned = g_data - mean

        rms = float(np.sqrt(np.mean(demeaned ** 2)))
        peak = float(np.max(np.abs(demeaned)))
        pk_pk = float(np.max(demeaned) - np.min(demeaned))

        if rms < 0.005:
            kurtosis = 3.0
        else:
            m4 = np.mean(demeaned ** 4)
            var = np.mean(demeaned ** 2)
            kurtosis = float(m4 / (var ** 2))

        return {
            "rms": rms,
            "peak": peak,
            "pk_pk": pk_pk,
            "kurtosis": kurtosis,
            "mean": float(mean)
        }

    @staticmethod
    def compute_fft(raw_data, sensitivity, sample_rate):
        """
        频域分析：FFT 频谱
        返回频率数组和幅度谱（单侧）
        """
        g_data = raw_data.astype(np.float32) * sensitivity
        mean = np.mean(g_data)
        demeaned = g_data - mean

        n = len(demeaned)
        windowed = demeaned * np.hanning(n)
        spectrum = fft(windowed)
        freqs = fftfreq(n, 1.0 / sample_rate)

        positive = n // 2
        freqs = freqs[:positive]
        magnitudes = 2.0 / n * np.abs(spectrum[:positive])

        return freqs.tolist(), magnitudes.tolist()

    @staticmethod
    def compute_envelope(raw_data, sensitivity, sample_rate,
                         hp_cutoff=500.0, lp_cutoff=2000.0):
        """
        包络解调分析
        高通滤波 → 取绝对值（整流）→ 低通滤波 → 包络波形
        用于检测轴承故障的特征频率
        """
        g_data = raw_data.astype(np.float32) * sensitivity
        mean = np.mean(g_data)
        demeaned = g_data - mean

        nyq = sample_rate / 2.0

        # 高通滤波：去掉低频机械振动，保留高频冲击
        if hp_cutoff < nyq:
            b_hp, a_hp = signal.butter(4, hp_cutoff / nyq, btype='high')
            filtered = signal.filtfilt(b_hp, a_hp, demeaned)
        else:
            filtered = demeaned

        # 取绝对值（相当于全波整流）
        rectified = np.abs(filtered)

        # 低通滤波：提取包络
        if lp_cutoff < nyq:
            b_lp, a_lp = signal.butter(4, lp_cutoff / nyq, btype='low')
            envelope = signal.filtfilt(b_lp, a_lp, rectified)
        else:
            envelope = rectified

        # 包络的 FFT
        n = len(envelope)
        windowed = envelope * np.hanning(n)
        spectrum = fft(windowed)
        freqs = fftfreq(n, 1.0 / sample_rate)
        positive = n // 2
        freqs_out = freqs[:positive]
        magnitudes = 2.0 / n * np.abs(spectrum[:positive])

        return envelope.tolist(), freqs_out.tolist(), magnitudes.tolist()
