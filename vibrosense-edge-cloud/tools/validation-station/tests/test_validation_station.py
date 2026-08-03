import argparse
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from validation_station import ValidationSession, analyze_log


class ValidationSessionTests(unittest.TestCase):
    def test_parses_frames_and_computes_interval(self):
        session = ValidationSession(min_frames=2, stability_check=False)
        session.add_line("[MAIN] 采样参数: 800 Hz × 2 sec = 1600 samples", epoch=100.0)
        session.add_line("[WEB] === Periodic sampling window opened (interval 60 sec) ===", epoch=100.5)
        session.add_line("[WEB] 采样完成，1600 samples，开始 DSP 计算", epoch=101.0)
        session.add_line("[WEB] 广播+CSV: V=0.20/0.21/0.19 K=3.0/3.1/3.2 Ap=0.010/0.011/0.009 Dp=1.0/1.1/0.9 alarm=0 T=25.0", epoch=102.0)
        session.add_line("[WEB] 采样完成，1600 samples，开始 DSP 计算", epoch=162.0)
        session.add_line("[WEB] 广播+CSV: V=0.21/0.20/0.20 K=3.1/3.0/3.2 Ap=0.010/0.011/0.009 Dp=1.0/1.1/0.9 alarm=0 T=25.2", epoch=163.0)
        session.add_line("[MQTT] Waveform axis=0 points=100 published", epoch=164.0)
        session.add_line("[MQTT] FFT axis=0 peaks=3 published", epoch=164.0)
        session.add_cloud_health({"mode": "real", "mqttConnected": True, "influxConnected": True}, epoch=165.0)

        metrics = session.metrics()
        self.assertEqual(metrics["frames"], 2)
        self.assertEqual(metrics["samples_per_frame"], [1600, 1600])
        self.assertAlmostEqual(metrics["frame_interval_sec"], 61.0)
        self.assertEqual(metrics["configured_interval_sec"], 60)
        self.assertEqual(metrics["expected_frame_interval_sec"], 62)
        self.assertEqual(session.report()["overall"], "PASS")

    def test_invalid_and_fault_lines_are_recorded(self):
        session = ValidationSession(stability_check=False)
        session.add_line("[WEB] 采样超时，强制关闭", epoch=100.0)
        self.assertEqual(len(session.errors), 1)
        self.assertEqual(session.report()["overall"], "FAIL")

    def test_startup_reset_is_ignored_and_steady_cv_excludes_warmup(self):
        session = ValidationSession(min_frames=4, warmup_frames=2)
        start = session.started_at
        session.add_line("rst:0x1 (POWERON),boot:0x8 (SPI_FAST_FLASH_BOOT)", epoch=start + 1)
        session.add_line("[MAIN] 采样参数: 800 Hz × 2 sec = 1600 samples", epoch=start + 1)
        session.add_line("[WEB] === Periodic sampling window opened (interval 60 sec) ===", epoch=start + 1)

        values = [2.0, 1.5, 1.0, 1.0]
        for index, value in enumerate(values):
            epoch = start + index * 62 + 2
            session.add_line("[WEB] 采样完成，1600 samples，开始 DSP 计算", epoch=epoch - 1)
            session.add_line(
                f"[WEB] 广播+CSV: V=0.10/0.10/{value:.2f} K=3.0/3.0/3.0 "
                "Ap=0.010/0.010/0.010 Dp=1.0/1.0/1.0 alarm=0 T=25.0",
                epoch=epoch,
            )

        session.add_line("[MQTT] Waveform axis=0 points=100 published", epoch=start + 250)
        session.add_line("[MQTT] FFT axis=0 peaks=3 published", epoch=start + 250)
        session.add_cloud_health({"mode": "real", "mqttConnected": True, "influxConnected": True}, epoch=start + 251)

        metrics = session.metrics()
        self.assertEqual(session.startup_reset_count, 1)
        self.assertEqual(session.runtime_reset_count, 0)
        self.assertEqual(len(session.errors), 0)
        self.assertAlmostEqual(metrics["steady_rms_cv_pct"], 0.0)
        self.assertEqual(session.report()["overall"], "PASS")

    def test_offline_log_replays_cloud_health(self):
        log_lines = [
            "2026-08-02T10:00:00+08:00\t[MAIN] 采样参数: 800 Hz × 2 sec = 1600 samples",
            "2026-08-02T10:00:01+08:00\t[WEB] 采样完成，1600 samples",
            "2026-08-02T10:00:02+08:00\t[WEB] 广播+CSV: V=0.20/0.21/0.19 K=3.0/3.1/3.2 Ap=0.010/0.011/0.009 Dp=1.0/1.1/0.9 alarm=0 T=25.0",
            "2026-08-02T10:01:02+08:00\t[WEB] 采样完成，1600 samples",
            "2026-08-02T10:01:03+08:00\t[WEB] 广播+CSV: V=0.21/0.20/0.20 K=3.1/3.0/3.2 Ap=0.010/0.011/0.009 Dp=1.0/1.1/0.9 alarm=0 T=25.2",
            "2026-08-02T10:01:04+08:00\t[MQTT] Waveform axis=0 points=100 published",
            "2026-08-02T10:01:04+08:00\t[MQTT] FFT axis=0 peaks=3 published",
            "2026-08-02T10:01:05+08:00\t[CLOUD] {\"mode\":\"real\",\"mqttConnected\":true,\"influxConnected\":true}",
        ]
        args = argparse.Namespace(expected_rate=800.0, expected_interval=60.0, min_frames=2, max_rms_cv=20.0, no_stability=True)
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            log_path = root / "serial.log"
            output_dir = root / "report"
            log_path.write_text("\n".join(log_lines), encoding="utf-8")
            report_path = analyze_log(log_path, output_dir, args)
            report = json.loads((output_dir / "report.json").read_text(encoding="utf-8"))

        self.assertEqual(report["overall"], "PASS")
        self.assertEqual(report["metrics"]["heartbeat_count"], 1)
        self.assertEqual(report_path.name, "report.html")


if __name__ == "__main__":
    unittest.main()
