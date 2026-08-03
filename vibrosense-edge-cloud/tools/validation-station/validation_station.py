"""VibroSense ESP32 serial validation station.

The parser is intentionally independent from Tkinter and pyserial so saved logs
can be analyzed in CI or on a machine without a GUI.
"""

from __future__ import annotations

import argparse
import csv
import html
import json
import math
import queue
import re
import statistics
import threading
import time
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from dataclasses import asdict, dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Iterable, Optional

try:
    import serial
    from serial.tools import list_ports
except ImportError:  # GUI reports a useful install message instead of failing import.
    serial = None
    list_ports = None


FRAME_RE = re.compile(
    r"广播\+CSV:\s*V=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"K=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"Ap=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"Dp=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"alarm=(\d+)\s+T=\s*([-+\d.]+)",
    re.IGNORECASE,
)
FRAME_EN_RE = re.compile(
    r"Broadcast\+CSV:\s*V=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"K=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"Ap=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"Dp=\s*([-+\d.]+)/([-+\d.]+)/([-+\d.]+)\s+"
    r"alarm=(\d+)\s+T=\s*([-+\d.]+)",
    re.IGNORECASE,
)
PARAM_RE = re.compile(
    r"(?:采样参数|sampling\s+parameters?)\s*:\s*(\d+)\s*Hz\s*[×x*]\s*"
    r"(\d+)\s*sec\s*=\s*(\d+)\s*samples",
    re.IGNORECASE,
)
COMPLETE_RE = re.compile(r"采样完成[,，]\s*(\d+)\s*samples|sampling\s+complete\s*[,，]?\s*(\d+)", re.IGNORECASE)
HEARTBEAT_RE = re.compile(
    r"active=(\d+)\s+next=(\d+)s.*?WiFi=(\w+).*?RSSI=(-?\d+).*?heap=(\d+)",
    re.IGNORECASE,
)
WINDOW_RE = re.compile(r"sampling window opened.*?interval\s+(\d+)\s*sec", re.IGNORECASE)
WAVEFORM_PUBLISHED_RE = re.compile(r"Waveform\s+axis=(\d+).*?published", re.IGNORECASE)
FFT_PUBLISHED_RE = re.compile(r"FFT\s+axis=(\d+).*?published", re.IGNORECASE)
ERROR_RE = re.compile(
    r"采样超时|连续失败|FAILED|WARNING|publish failed|allocation failed|"
    r"Guru Meditation|panic",
    re.IGNORECASE,
)
RESET_RE = re.compile(r"rst:\s*0x", re.IGNORECASE)


def now_iso(epoch: Optional[float] = None) -> str:
    return datetime.fromtimestamp(epoch or time.time(), timezone.utc).astimezone().isoformat(timespec="milliseconds")


def to_float(value: str) -> float:
    result = float(value)
    if not math.isfinite(result):
        raise ValueError("non-finite number")
    return result


def mean(values: list[float]) -> Optional[float]:
    return statistics.fmean(values) if values else None


def stddev(values: list[float]) -> Optional[float]:
    return statistics.stdev(values) if len(values) >= 2 else None


def cv_percent(values: list[float]) -> Optional[float]:
    avg = mean(values)
    deviation = stddev(values)
    if avg is None or deviation is None or abs(avg) < 1e-9:
        return None
    return abs(deviation / avg) * 100.0


@dataclass
class Frame:
    host_time: str
    epoch: float
    samples: Optional[int]
    vx: float
    vy: float
    vz: float
    kx: float
    ky: float
    kz: float
    axp: float
    ayp: float
    azp: float
    dpx: float
    dpy: float
    dpz: float
    alarm: int
    temperature: float

    @property
    def rms(self) -> float:
        return max(abs(self.vx), abs(self.vy), abs(self.vz))


class ValidationSession:
    """Thread-confined collection and analysis state."""

    def __init__(
        self,
        expected_rate: float = 800.0,
        expected_interval: float = 60.0,
        min_frames: int = 3,
        max_rms_cv: float = 20.0,
        stability_check: bool = True,
        warmup_frames: int = 5,
    ) -> None:
        self.expected_rate = expected_rate
        self.expected_interval = expected_interval
        self.min_frames = min_frames
        self.max_rms_cv = max_rms_cv
        self.stability_check = stability_check
        self.warmup_frames = max(0, warmup_frames)
        self.started_at = time.time()
        self.started_monotonic = time.monotonic()
        self.lines: list[dict[str, Any]] = []
        self.frames: list[Frame] = []
        self.sample_params: list[dict[str, Any]] = []
        self.heartbeats: list[dict[str, Any]] = []
        self.errors: list[dict[str, Any]] = []
        self.window_opens: list[dict[str, Any]] = []
        self.waveform_published = 0
        self.fft_published = 0
        self._pending_samples: Optional[int] = None
        self.startup_reset_count = 0
        self.runtime_reset_count = 0

    def add_line(self, line: str, epoch: Optional[float] = None) -> list[dict[str, Any]]:
        epoch = epoch or time.time()
        line = line.rstrip("\r\n")
        if not line:
            return []

        events: list[dict[str, Any]] = []
        self.lines.append({"host_time": now_iso(epoch), "epoch": epoch, "line": line})

        params = PARAM_RE.search(line)
        if params:
            rate, duration, samples = map(int, params.groups())
            event = {"type": "sample_params", "rate_hz": rate, "duration_sec": duration, "samples": samples}
            self.sample_params.append(event)
            events.append(event)

        completed = COMPLETE_RE.search(line)
        if completed:
            samples = next((int(value) for value in completed.groups() if value is not None), None)
            self._pending_samples = samples
            events.append({"type": "sample_complete", "samples": samples})

        window = WINDOW_RE.search(line)
        if window:
            event = {"type": "window_open", "interval_sec": int(window.group(1))}
            self.window_opens.append({**event, "epoch": epoch})
            events.append(event)

        heartbeat = HEARTBEAT_RE.search(line)
        if heartbeat:
            active, next_sample, wifi, rssi, heap = heartbeat.groups()
            event = {
                "type": "heartbeat",
                "active": int(active),
                "next_sec": int(next_sample),
                "wifi": wifi,
                "rssi_dbm": int(rssi),
                "heap_bytes": int(heap),
                "epoch": epoch,
            }
            self.heartbeats.append(event)
            events.append(event)

        frame_match = FRAME_RE.search(line) or FRAME_EN_RE.search(line)
        if frame_match:
            values = frame_match.groups()
            try:
                numeric = [to_float(value) for value in values[:12]]
                alarm = int(values[12])
                temperature = to_float(values[13])
                frame = Frame(
                    host_time=now_iso(epoch),
                    epoch=epoch,
                    samples=self._pending_samples,
                    vx=numeric[0], vy=numeric[1], vz=numeric[2],
                    kx=numeric[3], ky=numeric[4], kz=numeric[5],
                    axp=numeric[6], ayp=numeric[7], azp=numeric[8],
                    dpx=numeric[9], dpy=numeric[10], dpz=numeric[11],
                    alarm=alarm,
                    temperature=temperature,
                )
                self.frames.append(frame)
                self._pending_samples = None
                events.append({"type": "frame", "frame": frame})
            except (ValueError, IndexError):
                self._add_error(epoch, "invalid feature frame", line, events)

        if WAVEFORM_PUBLISHED_RE.search(line):
            self.waveform_published += 1
            events.append({"type": "waveform_published"})
        if FFT_PUBLISHED_RE.search(line):
            self.fft_published += 1
            events.append({"type": "fft_published"})
        if RESET_RE.search(line):
            if epoch - self.started_at <= 15.0:
                self.startup_reset_count += 1
                events.append({"type": "startup_reset", "line": line})
            else:
                self.runtime_reset_count += 1
                self._add_error(epoch, "runtime reset", line, events)
        elif ERROR_RE.search(line):
            self._add_error(epoch, "firmware or MQTT error", line, events)

        return events

    def _add_error(self, epoch: float, kind: str, line: str, events: list[dict[str, Any]]) -> None:
        error = {"type": "error", "kind": kind, "host_time": now_iso(epoch), "line": line}
        self.errors.append(error)
        events.append(error)

    def add_cloud_health(self, payload: dict[str, Any], epoch: Optional[float] = None) -> None:
        epoch = epoch or time.time()
        self.lines.append({"host_time": now_iso(epoch), "epoch": epoch, "line": "[CLOUD] " + json.dumps(payload, ensure_ascii=False)})
        self.heartbeats.append({
            "type": "cloud_health",
            "mqtt_connected": bool(payload.get("mqttConnected")),
            "influx_connected": bool(payload.get("influxConnected")),
            "mode": payload.get("mode", ""),
            "epoch": epoch,
        })

    def elapsed_seconds(self) -> float:
        return max(0.0, time.monotonic() - self.started_monotonic)

    def metrics(self) -> dict[str, Any]:
        rates = [item["rate_hz"] for item in self.sample_params]
        sample_counts = [frame.samples for frame in self.frames if frame.samples is not None]
        frame_epochs = [frame.epoch for frame in self.frames]
        intervals = [b - a for a, b in zip(frame_epochs, frame_epochs[1:])]
        rms = [frame.rms for frame in self.frames]
        steady_frames = self.frames[self.warmup_frames:]
        steady_rms = [frame.rms for frame in steady_frames]
        temperatures = [frame.temperature for frame in self.frames]
        sample_target = self.sample_params[-1]["samples"] if self.sample_params else None
        rate = rates[-1] if rates else None
        sample_duration = self.sample_params[-1]["duration_sec"] if self.sample_params else 0
        configured_interval = self.window_opens[-1]["interval_sec"] if self.window_opens else None

        return {
            "elapsed_sec": round(self.elapsed_seconds(), 2),
            "frames": len(self.frames),
            "sample_rate_hz": rate,
            "expected_sample_rate_hz": self.expected_rate,
            "sample_rate_error_pct": round(abs(rate - self.expected_rate) / self.expected_rate * 100, 3) if rate else None,
            "samples_per_frame": sample_counts,
            "expected_samples_per_frame": sample_target,
            "sample_count_mean": round(mean([float(v) for v in sample_counts]) or 0, 3) if sample_counts else None,
            "frame_interval_sec": round(mean(intervals) or 0, 3) if intervals else None,
            "frame_interval_jitter_sec": round(stddev(intervals) or 0, 3) if intervals else None,
            "expected_interval_sec": self.expected_interval,
            "configured_interval_sec": configured_interval,
            "sample_duration_sec": sample_duration,
            "expected_frame_interval_sec": round(self.expected_interval + sample_duration, 3),
            "rms_mean": round(mean(rms) or 0, 5) if rms else None,
            "rms_std": round(stddev(rms) or 0, 5) if len(rms) >= 2 else None,
            "rms_cv_pct": round(cv_percent(rms) or 0, 3) if len(rms) >= 2 else None,
            "warmup_frames": self.warmup_frames,
            "steady_frames": len(steady_frames),
            "steady_rms_mean": round(mean(steady_rms) or 0, 5) if steady_rms else None,
            "steady_rms_cv_pct": round(cv_percent(steady_rms) or 0, 3) if len(steady_rms) >= 2 else None,
            "axis_cv_pct": {
                axis: round(cv_percent([abs(getattr(frame, f"v{axis}")) for frame in steady_frames]) or 0, 3)
                if len(steady_frames) >= 2 else None
                for axis in ("x", "y", "z")
            },
            "temperature_mean_c": round(mean(temperatures) or 0, 3) if temperatures else None,
            "temperature_drift_c": round(max(temperatures) - min(temperatures), 3) if temperatures else None,
            "alarm_frames": sum(1 for frame in self.frames if frame.alarm > 0),
            "waveform_published": self.waveform_published,
            "fft_published": self.fft_published,
            "error_count": len(self.errors),
            "startup_reset_count": self.startup_reset_count,
            "runtime_reset_count": self.runtime_reset_count,
            "heartbeat_count": len(self.heartbeats),
        }

    def checks(self) -> list[dict[str, Any]]:
        metrics = self.metrics()
        checks: list[dict[str, Any]] = []

        def add(name: str, status: str, detail: str) -> None:
            checks.append({"name": name, "status": status, "detail": detail})

        rate = metrics["sample_rate_hz"]
        if rate is None:
            add("采样率", "INSUFFICIENT_DATA", "未解析到固件采样参数")
        elif metrics["sample_rate_error_pct"] <= 2.0:
            add("采样率", "PASS", f"{rate:g} Hz，误差 {metrics['sample_rate_error_pct']:.3f}%")
        else:
            add("采样率", "FAIL", f"{rate:g} Hz，误差 {metrics['sample_rate_error_pct']:.3f}%")

        counts = metrics["samples_per_frame"]
        target = metrics["expected_samples_per_frame"]
        if not counts or target is None:
            add("每帧样本数", "INSUFFICIENT_DATA", "没有完整采样帧")
        elif all(abs(value - target) <= max(1, target * 0.01) for value in counts):
            add("每帧样本数", "PASS", f"{counts}，目标 {target}")
        else:
            add("每帧样本数", "FAIL", f"{counts}，目标 {target}")

        if len(self.frames) < self.min_frames:
            add("样本数量", "INSUFFICIENT_DATA", f"已获得 {len(self.frames)} 帧，建议至少 {self.min_frames} 帧")
        else:
            add("样本数量", "PASS", f"已获得 {len(self.frames)} 帧")

        configured_interval = metrics["configured_interval_sec"]
        if configured_interval is not None:
            if abs(configured_interval - self.expected_interval) <= 1.0:
                add("固件间隔参数", "PASS", f"配置 {configured_interval:g} 秒")
            else:
                add("固件间隔参数", "FAIL", f"配置 {configured_interval:g} 秒，期望 {self.expected_interval:g} 秒")

        intervals = [b.epoch - a.epoch for a, b in zip(self.frames, self.frames[1:])]
        if not intervals:
            add("采集周期", "INSUFFICIENT_DATA", "至少需要两帧才能计算周期")
        elif all(abs(value - metrics["expected_frame_interval_sec"]) <= max(2.0, metrics["expected_frame_interval_sec"] * 0.1) for value in intervals):
            add(
                "采集周期",
                "PASS",
                f"平均 {mean(intervals):.2f} 秒，配置间隔 {self.expected_interval:g} 秒 + 采样 {metrics['sample_duration_sec']:g} 秒",
            )
        else:
            add(
                "采集周期",
                "FAIL",
                f"实际周期 {[round(value, 2) for value in intervals]} 秒，期望约 {metrics['expected_frame_interval_sec']:g} 秒",
            )

        if self.errors:
            add("固件/MQTT异常", "FAIL", f"发现 {len(self.errors)} 条异常，详见 report.json")
        else:
            startup_detail = f"，忽略测试启动复位 {self.startup_reset_count} 次" if self.startup_reset_count else ""
            add("固件/MQTT异常", "PASS", f"未发现运行中超时、重启、发布失败或内存分配异常{startup_detail}")

        if self.stability_check:
            rms_cv = metrics["steady_rms_cv_pct"]
            required_steady_frames = max(2, self.min_frames - self.warmup_frames)
            if len(self.frames) < self.min_frames or metrics["steady_frames"] < required_steady_frames or rms_cv is None:
                add("静止RMS重复性", "INSUFFICIENT_DATA", f"需要至少 {required_steady_frames} 帧稳态数据才能判断 CV")
            elif rms_cv <= self.max_rms_cv:
                add(
                    "静止RMS重复性", "PASS",
                    f"稳态 CV={rms_cv:.2f}%，阈值 {self.max_rms_cv:g}%；"
                    f"全量 CV={metrics['rms_cv_pct']:.2f}%，已排除前 {self.warmup_frames} 帧预热",
                )
            else:
                add(
                    "静止RMS重复性", "FAIL",
                    f"稳态 CV={rms_cv:.2f}%，阈值 {self.max_rms_cv:g}%；"
                    f"全量 CV={metrics['rms_cv_pct']:.2f}%",
                )

        if self.waveform_published == 0:
            add("波形上传", "INSUFFICIENT_DATA", "没有解析到 MQTT waveform published")
        else:
            add("波形上传", "PASS", f"解析到 {self.waveform_published} 个轴发布事件")
        if self.fft_published == 0:
            add("FFT上传", "INSUFFICIENT_DATA", "没有解析到 MQTT FFT published")
        else:
            add("FFT上传", "PASS", f"解析到 {self.fft_published} 个轴发布事件")

        cloud_events = [item for item in self.heartbeats if item.get("type") == "cloud_health"]
        if cloud_events and all(item["mqtt_connected"] and item["influx_connected"] for item in cloud_events):
            add("云端健康", "PASS", f"{len(cloud_events)} 次检查均正常")
        elif cloud_events:
            add("云端健康", "FAIL", "MQTT 或 InfluxDB 曾经断开")
        else:
            add("云端健康", "INSUFFICIENT_DATA", "未连接或未检测到云端健康接口")

        return checks

    def report(self, metadata: Optional[dict[str, Any]] = None) -> dict[str, Any]:
        checks = self.checks()
        statuses = {check["status"] for check in checks}
        if "FAIL" in statuses:
            overall = "FAIL"
        elif "INSUFFICIENT_DATA" in statuses:
            overall = "INSUFFICIENT_DATA"
        else:
            overall = "PASS"
        return {
            "overall": overall,
            "metadata": metadata or {},
            "started_at": now_iso(self.started_at),
            "metrics": self.metrics(),
            "checks": checks,
            "errors": self.errors,
        }


def write_report(session: ValidationSession, output_dir: Path, metadata: Optional[dict[str, Any]] = None) -> Path:
    output_dir.mkdir(parents=True, exist_ok=True)
    report = session.report(metadata)

    with (output_dir / "serial.log").open("w", encoding="utf-8") as file:
        for item in session.lines:
            file.write(f"{item['host_time']}\t{item['line']}\n")

    with (output_dir / "frames.csv").open("w", encoding="utf-8-sig", newline="") as file:
        fields = ["host_time", "samples", "vx", "vy", "vz", "rms", "kx", "ky", "kz", "axp", "ayp", "azp", "dpx", "dpy", "dpz", "alarm", "temperature"]
        writer = csv.DictWriter(file, fieldnames=fields)
        writer.writeheader()
        for frame in session.frames:
            row = asdict(frame)
            row["rms"] = frame.rms
            row.pop("epoch", None)
            writer.writerow(row)

    (output_dir / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    write_html_report(report, output_dir / "report.html")
    return output_dir / "report.html"


def write_html_report(report: dict[str, Any], destination: Path) -> None:
    def cell(value: Any) -> str:
        return html.escape(str(value))

    check_rows = "".join(
        f"<tr><td>{cell(item['name'])}</td><td class=\"{cell(item['status']).lower()}\">{cell(item['status'])}</td><td>{cell(item['detail'])}</td></tr>"
        for item in report["checks"]
    )
    metric_rows = "".join(
        f"<tr><td>{cell(key)}</td><td>{cell(value)}</td></tr>"
        for key, value in report["metrics"].items()
    )
    error_rows = "".join(
        f"<li>{cell(item['host_time'])}: {cell(item['line'])}</li>" for item in report["errors"]
    ) or "<li>无</li>"
    overall = cell(report["overall"])
    destination.write_text(
        f"""<!doctype html>
<html lang=\"zh-CN\"><head><meta charset=\"utf-8\"><title>VibroSense Validation Report</title>
<style>body{{font-family:Segoe UI,Microsoft YaHei,sans-serif;margin:32px;color:#172033;background:#f4f7fb}}main{{max-width:1000px;margin:auto;background:#fff;padding:28px;border:1px solid #d9e1ec;border-radius:8px}}h1{{margin-top:0}}.overall{{font-size:24px;font-weight:700;color:#2563eb}}table{{border-collapse:collapse;width:100%;margin:12px 0 24px}}th,td{{border:1px solid #d9e1ec;padding:8px;text-align:left}}th{{background:#eef3f8}}.pass{{color:#15803d;font-weight:700}}.fail{{color:#b91c1c;font-weight:700}}.insufficient_data{{color:#a16207;font-weight:700}}code{{white-space:pre-wrap}}</style></head>
<body><main><h1>VibroSense 测试报告</h1><p class=\"overall\">总体结果：{overall}</p>
<h2>判定项</h2><table><tr><th>项目</th><th>结果</th><th>说明</th></tr>{check_rows}</table>
<h2>原始指标</h2><table><tr><th>指标</th><th>值</th></tr>{metric_rows}</table>
<h2>异常</h2><ul>{error_rows}</ul>
<p>本报告只能证明日志中可观测的采样与链路行为。绝对精度需要参考振动源，功耗需要外部电流仪器。</p></main></body></html>""",
        encoding="utf-8",
    )


class SerialCollector(threading.Thread):
    def __init__(self, port: str, on_line: Callable[[str], None], baudrate: int = 115200) -> None:
        super().__init__(daemon=True)
        self.port = port
        self.on_line = on_line
        self.baudrate = baudrate
        self.stop_event = threading.Event()
        self.error: Optional[str] = None

    def run(self) -> None:
        if serial is None:
            self.error = "未安装 pyserial，请先运行 run.ps1"
            return
        try:
            with serial.Serial(self.port, self.baudrate, timeout=0.2) as connection:
                while not self.stop_event.is_set():
                    raw = connection.readline()
                    if raw:
                        self.on_line(raw.decode("utf-8", errors="replace").strip())
        except Exception as exc:  # serial.SerialException differs across pyserial versions.
            self.error = str(exc)

    def stop(self) -> None:
        self.stop_event.set()


class CloudHealthCollector(threading.Thread):
    def __init__(self, base_url: str, on_health: Callable[[dict[str, Any]], None]) -> None:
        super().__init__(daemon=True)
        self.base_url = base_url.rstrip("/")
        self.on_health = on_health
        self.stop_event = threading.Event()

    def run(self) -> None:
        while not self.stop_event.is_set():
            try:
                request = urllib.request.Request(self.base_url + "/api/health", headers={"Accept": "application/json"})
                with urllib.request.urlopen(request, timeout=3) as response:
                    payload = json.loads(response.read().decode("utf-8"))
                    data = payload.get("data", payload)
                    self.on_health(data if isinstance(data, dict) else {})
            except (urllib.error.URLError, TimeoutError, ValueError, OSError):
                pass
            self.stop_event.wait(5.0)

    def stop(self) -> None:
        self.stop_event.set()


def available_ports() -> list[str]:
    if list_ports is None:
        return []
    return [item.device for item in list_ports.comports()]


def parse_capture_time(line: str) -> tuple[float, str]:
    match = re.match(r"^(\d{4}-\d{2}-\d{2}T[^\t]+)\t(.*)$", line.rstrip("\r\n"))
    if not match:
        return time.time(), line
    try:
        stamp = datetime.fromisoformat(match.group(1)).timestamp()
        return stamp, match.group(2)
    except ValueError:
        return time.time(), match.group(2)


def analyze_log(log_path: Path, output_dir: Path, args: argparse.Namespace) -> Path:
    session = ValidationSession(
        args.expected_rate,
        args.expected_interval,
        args.min_frames,
        args.max_rms_cv,
        not args.no_stability,
        getattr(args, "warmup_frames", 5),
    )
    for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        epoch, content = parse_capture_time(line)
        if content.startswith("[CLOUD] "):
            try:
                payload = json.loads(content[len("[CLOUD] "):])
            except (TypeError, ValueError):
                payload = None
            if isinstance(payload, dict):
                session.add_cloud_health(payload, epoch=epoch)
                continue
        session.add_line(content, epoch=epoch)
    return write_report(session, output_dir, {"source_log": str(log_path), "mode": "offline"})


class ValidationController:
    """Owns one live serial test and exposes a thread-safe state snapshot."""

    def __init__(self, report_root: Path) -> None:
        self.report_root = report_root
        self.lock = threading.RLock()
        self.session: Optional[ValidationSession] = None
        self.collector: Optional[SerialCollector] = None
        self.cloud_collector: Optional[CloudHealthCollector] = None
        self.duration_seconds = 0.0
        self.started_monotonic = 0.0
        self.status = "未开始"
        self.report_path: Optional[Path] = None
        self.recent_lines: list[str] = []

    def _on_serial_line(self, line: str) -> None:
        with self.lock:
            if not self.session:
                return
            self.session.add_line(line)
            self.recent_lines = (self.recent_lines + [line])[-120:]

    def _on_cloud_health(self, payload: dict[str, Any]) -> None:
        with self.lock:
            if self.session:
                self.session.add_cloud_health(payload)

    def start(self, config: dict[str, Any]) -> None:
        with self.lock:
            if self.collector and self.collector.is_alive():
                raise ValueError("已有测试正在运行")
            if serial is None:
                raise ValueError("当前 Python 没有 pyserial，请运行 run.ps1 安装依赖")
            port = str(config.get("port", "")).strip()
            if not port:
                raise ValueError("必须选择串口")
            duration = float(config.get("duration", 300))
            expected_rate = float(config.get("expected_rate", 800))
            expected_interval = float(config.get("expected_interval", 60))
            min_frames = int(config.get("min_frames", 3))
            max_cv = float(config.get("max_rms_cv", 20))
            stability = bool(config.get("stability_check", True))
            warmup_frames = int(config.get("warmup_frames", 5))
            if min(duration, expected_rate, expected_interval, max_cv) <= 0 or min_frames < 1 or warmup_frames < 0:
                raise ValueError("测试参数必须为正数")

            self.session = ValidationSession(
                expected_rate, expected_interval, min_frames, max_cv, stability, warmup_frames
            )
            self.duration_seconds = duration
            self.started_monotonic = time.monotonic()
            self.status = "采集中"
            self.report_path = None
            self.recent_lines = [f"[TEST] 开始，串口={port}，计划 {duration:g} 秒"]
            self.collector = SerialCollector(port, self._on_serial_line)
            self.collector.start()
            cloud_url = str(config.get("cloud_url", "")).strip()
            self.cloud_collector = CloudHealthCollector(cloud_url, self._on_cloud_health) if cloud_url else None
            if self.cloud_collector:
                self.cloud_collector.start()
            threading.Thread(target=self._watch_duration, daemon=True).start()

    def _watch_duration(self) -> None:
        while True:
            with self.lock:
                running = bool(self.collector and self.collector.is_alive())
                expired = running and time.monotonic() - self.started_monotonic >= self.duration_seconds
            if not running:
                return
            if expired:
                self.stop()
                return
            time.sleep(0.2)

    def stop(self) -> Optional[Path]:
        with self.lock:
            collector = self.collector
            cloud_collector = self.cloud_collector
            session = self.session
            self.collector = None
            self.cloud_collector = None
        if collector:
            collector.stop()
            collector.join(timeout=1.5)
        if cloud_collector:
            cloud_collector.stop()
            cloud_collector.join(timeout=1.5)
        if not session:
            with self.lock:
                self.status = "未开始"
            return None

        report_dir = self.report_root / datetime.now().strftime("%Y%m%d_%H%M%S")
        report_path = write_report(session, report_dir, {"mode": "web_serial"})
        with self.lock:
            self.report_path = report_path
            self.status = f"完成：{session.report()['overall']}"
            if collector and collector.error:
                self.recent_lines.append("[SERIAL ERROR] " + collector.error)
            self.recent_lines.append("[REPORT] " + str(report_path))
        return report_path

    def state(self) -> dict[str, Any]:
        with self.lock:
            session = self.session
            elapsed = min(time.monotonic() - self.started_monotonic, self.duration_seconds) if self.started_monotonic else 0
            return {
                "status": self.status,
                "running": bool(self.collector and self.collector.is_alive()),
                "elapsed_sec": round(max(0.0, elapsed), 2),
                "duration_sec": self.duration_seconds,
                "ports": available_ports(),
                "metrics": session.metrics() if session else {},
                "checks": session.checks() if session else [],
                "report_path": str(self.report_path) if self.report_path else None,
                "recent_lines": self.recent_lines[-80:],
            }


WEB_APP = r"""<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>VibroSense Validation Station</title>
<style>
:root{font-family:Segoe UI,Microsoft YaHei,sans-serif;color:#162033;background:#eef3f8}*{box-sizing:border-box}body{margin:0}
header{background:#0f172a;color:#fff;padding:18px 24px}header h1{margin:0;font-size:22px}header p{margin:5px 0 0;color:#aab8ce;font-size:13px}
main{max-width:1240px;margin:0 auto;padding:18px}.panel{background:#fff;border:1px solid #d6e0ec;border-radius:8px;padding:16px;margin-bottom:14px;box-shadow:0 2px 8px #1720330b}
.form{display:grid;grid-template-columns:repeat(4,minmax(150px,1fr));gap:12px}.field label{display:block;font-size:12px;color:#5f6f84;margin-bottom:5px}.field input,.field select{width:100%;height:36px;border:1px solid #cbd5e1;border-radius:5px;padding:0 9px;font-size:14px;background:#fff}
.actions{grid-column:1 / -1;display:flex;gap:8px;align-items:end;flex-wrap:wrap}.button{height:36px;border:0;border-radius:5px;padding:0 15px;cursor:pointer;font-weight:600;white-space:nowrap}.primary{background:#2563eb;color:#fff}.danger{background:#dc2626;color:#fff}.muted{background:#e2e8f0;color:#243248}.button:disabled{opacity:.45;cursor:not-allowed}
.metrics{display:grid;grid-template-columns:repeat(5,1fr);gap:10px}.metric{background:#f8fafc;border:1px solid #e2e8f0;border-radius:6px;padding:12px}.metric small{display:block;color:#718096;font-size:12px}.metric strong{display:block;margin-top:4px;font-size:18px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.split{display:grid;grid-template-columns:1fr 1fr;gap:14px}h2{font-size:16px;margin:0 0 10px}table{border-collapse:collapse;width:100%;font-size:13px}th,td{border-bottom:1px solid #e2e8f0;padding:8px;text-align:left}th{color:#63738a;background:#f8fafc}.PASS{color:#15803d;font-weight:700}.FAIL{color:#b91c1c;font-weight:700}.INSUFFICIENT_DATA{color:#a16207;font-weight:700}
pre{height:270px;overflow:auto;background:#0b1220;color:#dbeafe;border-radius:5px;padding:12px;font:12px Consolas,monospace;white-space:pre-wrap;margin:0}.notice{font-size:13px;color:#5f6f84}.result{font-size:20px;font-weight:700}.result.PASS{color:#15803d}.result.FAIL{color:#b91c1c}.result.INSUFFICIENT_DATA{color:#a16207}
@media(max-width:850px){.form,.split{grid-template-columns:1fr 1fr}.metrics{grid-template-columns:repeat(2,1fr)}}@media(max-width:560px){.form,.split{grid-template-columns:1fr}.actions{align-items:stretch;flex-wrap:wrap}}
</style></head><body>
<header><h1>VibroSense 传感器验证测试站</h1><p>读取 ESP32 串口日志，统计采样、周期、RMS、温度、异常和云端健康状态</p></header>
<main><section class="panel"><div class="form">
<div class="field"><label>串口</label><select id="port"></select></div><div class="field"><label>测试时长（秒）</label><input id="duration" value="300" type="number" min="1" step="1" aria-describedby="duration-help"></div>
 <div class="field"><label>期望采样率（Hz）</label><input id="rate" value="800" type="number" min="1"></div><div class="field"><label>期望固件间隔（秒）</label><input id="interval" value="60" type="number" min="1"></div>
<div class="field"><label>最少完整帧数</label><input id="minFrames" value="3" type="number" min="1"></div><div class="field"><label>最大稳态 RMS CV（%）</label><input id="maxCv" value="20" type="number" min="0.1"></div>
<div class="field"><label>预热帧数</label><input id="warmupFrames" value="5" type="number" min="0"></div>
<div class="field"><label>云端地址</label><input id="cloud" value="http://127.0.0.1:8080"></div><div class="field"><label>判定模式</label><select id="stability"><option value="true">包含静止重复性判定</option><option value="false">只判定采集链路</option></select></div>
<div class="actions"><button class="button muted" id="refresh">刷新串口</button><button class="button primary" id="start">开始测试</button><button class="button danger" id="stop" disabled>停止并生成报告</button></div>
</div><p id="duration-help" class="notice">测试时长可直接修改为任意正整数秒，1200 只是上次测试使用的数值；测试运行中参数会锁定。本工具不能替代功耗仪或标准振动源。</p></section>
<section class="panel"><div id="result" class="result">未开始</div><div class="metrics"><div class="metric"><small>进度</small><strong id="elapsed">0 / 0 s</strong></div><div class="metric"><small>完成帧数</small><strong id="frames">0</strong></div><div class="metric"><small>RMS</small><strong id="rms">-</strong></div><div class="metric"><small>稳态 RMS CV</small><strong id="steadyRmsCv">-</strong></div><div class="metric"><small>温度</small><strong id="temp">-</strong></div><div class="metric"><small>错误数</small><strong id="errors">0</strong></div></div></section>
<section class="panel"><h2>自动判定</h2><table><thead><tr><th>项目</th><th>结果</th><th>说明</th></tr></thead><tbody id="checks"><tr><td colspan="3">暂无数据</td></tr></tbody></table></section>
<section class="split"><section class="panel"><h2>实时串口日志</h2><pre id="logs">暂无日志</pre></section><section class="panel"><h2>报告</h2><p id="report">测试完成后会生成 serial.log、frames.csv、report.json 和 report.html。</p><p class="notice">功耗测量：使用 INA219/INA226、Joulescope、Otii 或 USB 功率计，并将数据另行保存。</p></section></section></main>
<script>
const $=id=>document.getElementById(id);let lastState=null;
const CONFIG_KEY='vibrosense.validation.config';
const CONFIG_FIELDS=['port','duration','rate','interval','minFrames','maxCv','warmupFrames','cloud','stability'];
function loadConfig(){try{const saved=JSON.parse(localStorage.getItem(CONFIG_KEY)||'{}');CONFIG_FIELDS.forEach(id=>{if(saved[id]!==undefined)$(id).value=String(saved[id])})}catch(_){}}
function saveConfig(){try{const saved={};CONFIG_FIELDS.forEach(id=>{saved[id]=$(id).value});localStorage.setItem(CONFIG_KEY,JSON.stringify(saved))}catch(_){}}
function esc(v){return String(v??'').replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]))}
async function api(path,options){const r=await fetch(path,options);const d=await r.json();if(!r.ok)throw new Error(d.error||'请求失败');return d}
async function ports(){const s=await api('/api/state');const selected=$('port').value||'COM10';$('port').innerHTML=(s.ports||[]).map(p=>`<option>${esc(p)}</option>`).join('');if((s.ports||[]).includes(selected))$('port').value=selected;else if((s.ports||[]).includes('COM10'))$('port').value='COM10'}
function render(s){lastState=s;$('result').textContent=s.status;$('result').className='result '+(s.status.includes('PASS')?'PASS':s.status.includes('FAIL')?'FAIL':s.status.includes('INSUFFICIENT')?'INSUFFICIENT_DATA':'');$('elapsed').textContent=`${s.elapsed_sec||0} / ${s.duration_sec||0} s`;$('frames').textContent=s.metrics.frames??0;$('errors').textContent=s.metrics.error_count??0;$('rms').textContent=s.metrics.rms_mean==null?'-':`${s.metrics.rms_mean} (全量 CV ${s.metrics.rms_cv_pct??'-'}%)`;$('steadyRmsCv').textContent=s.metrics.steady_rms_cv_pct==null?'-':`${s.metrics.steady_rms_cv_pct}%`;$('temp').textContent=s.metrics.temperature_mean_c==null?'-':`${s.metrics.temperature_mean_c} °C`;$('start').disabled=s.running;$('stop').disabled=!s.running;$('checks').innerHTML=(s.checks||[]).map(c=>`<tr><td>${esc(c.name)}</td><td class="${esc(c.status)}">${esc(c.status)}</td><td>${esc(c.detail)}</td></tr>`).join('')||'<tr><td colspan="3">暂无数据</td></tr>';$('logs').textContent=(s.recent_lines||[]).join('\n')||'暂无日志';if(s.report_path)$('report').innerHTML=`报告已生成：<code>${esc(s.report_path)}</code>`}
async function refresh(){try{render(await api('/api/state'))}catch(e){$('result').textContent=e.message}};
CONFIG_FIELDS.forEach(id=>$(id).addEventListener('change',saveConfig));
$('refresh').onclick=ports;$('start').onclick=async()=>{try{saveConfig();await api('/api/start',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({port:$('port').value,duration:+$('duration').value,expected_rate:+$('rate').value,expected_interval:+$('interval').value,min_frames:+$('minFrames').value,warmup_frames:+$('warmupFrames').value,max_rms_cv:+$('maxCv').value,stability_check:$('stability').value==='true',cloud_url:$('cloud').value})});await refresh()}catch(e){alert(e.message)}};
$('stop').onclick=async()=>{try{await api('/api/stop',{method:'POST'});await refresh()}catch(e){alert(e.message)}};ports().catch(()=>{});refresh();setInterval(refresh,700);
</script></body></html>"""


def run_web(host: str = "127.0.0.1", listen_port: int = 8765) -> None:
    controller = ValidationController(Path(__file__).resolve().parent / "reports")

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, _format: str, *args: Any) -> None:
            return

        def send_json(self, status: int, payload: dict[str, Any]) -> None:
            body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self) -> None:
            if self.path == "/" or self.path.startswith("/index.html"):
                body = WEB_APP.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
            elif self.path == "/api/state":
                self.send_json(200, controller.state())
            else:
                self.send_json(404, {"error": "not found"})

        def do_POST(self) -> None:
            length = int(self.headers.get("Content-Length", "0"))
            try:
                body = self.rfile.read(length) if length else b"{}"
                payload = json.loads(body.decode("utf-8"))
            except (ValueError, UnicodeDecodeError):
                self.send_json(400, {"error": "invalid JSON"})
                return
            try:
                if self.path == "/api/start":
                    controller.start(payload)
                    self.send_json(200, {"ok": True})
                elif self.path == "/api/stop":
                    report_path = controller.stop()
                    self.send_json(200, {"ok": True, "report_path": str(report_path) if report_path else None})
                else:
                    self.send_json(404, {"error": "not found"})
            except ValueError as exc:
                self.send_json(400, {"error": str(exc)})

    server = ThreadingHTTPServer((host, listen_port), Handler)
    print(f"VibroSense Validation Station: http://{host}:{listen_port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        controller.stop()
        server.server_close()


def run_gui() -> None:
    try:
        import tkinter as tk
        from tkinter import filedialog, messagebox, ttk
    except ImportError as exc:
        raise SystemExit(f"Tkinter 不可用，请安装带 Tk 的 Python: {exc}") from exc

    root = tk.Tk()
    root.title("VibroSense 传感器验证测试站")
    root.geometry("1080x720")
    root.minsize(860, 560)

    port_var = tk.StringVar(value="COM10")
    duration_var = tk.StringVar(value="300")
    expected_rate_var = tk.StringVar(value="800")
    expected_interval_var = tk.StringVar(value="60")
    min_frames_var = tk.StringVar(value="3")
    max_cv_var = tk.StringVar(value="20")
    warmup_frames_var = tk.StringVar(value="5")
    cloud_url_var = tk.StringVar(value="http://127.0.0.1:8080")
    stability_var = tk.BooleanVar(value=True)
    elapsed_var = tk.StringVar(value="0 s")
    frame_var = tk.StringVar(value="0")
    rms_var = tk.StringVar(value="-" )
    temp_var = tk.StringVar(value="-")
    status_var = tk.StringVar(value="未开始")

    session: Optional[ValidationSession] = None
    collector: Optional[SerialCollector] = None
    cloud_collector: Optional[CloudHealthCollector] = None
    ui_queue: queue.Queue[tuple[str, Any]] = queue.Queue()
    report_path: Optional[Path] = None
    started_monotonic = 0.0
    duration_seconds = 0.0

    def add_log(message: str) -> None:
        log_text.configure(state="normal")
        log_text.insert("end", message + "\n")
        log_text.see("end")
        log_text.configure(state="disabled")

    def on_serial_line(line: str) -> None:
        ui_queue.put(("serial", line))

    def on_cloud_health(payload: dict[str, Any]) -> None:
        ui_queue.put(("cloud", payload))

    def refresh_ports() -> None:
        ports = available_ports()
        port_combo["values"] = ports
        if ports and port_var.get() not in ports:
            port_var.set(ports[0])
        status_var.set(f"发现 {len(ports)} 个串口")

    def parse_config() -> tuple[int, float, float, int, float, int]:
        duration = int(float(duration_var.get()))
        expected_rate = float(expected_rate_var.get())
        expected_interval = float(expected_interval_var.get())
        min_frames = int(min_frames_var.get())
        max_cv = float(max_cv_var.get())
        warmup_frames = int(warmup_frames_var.get())
        if duration <= 0 or expected_rate <= 0 or expected_interval <= 0 or min_frames < 1 or max_cv <= 0 or warmup_frames < 0:
            raise ValueError("测试参数必须为正数")
        return duration, expected_rate, expected_interval, min_frames, max_cv, warmup_frames

    def start_test() -> None:
        nonlocal session, collector, cloud_collector, started_monotonic, duration_seconds
        if collector and collector.is_alive():
            return
        try:
            duration_seconds, expected_rate, expected_interval, min_frames, max_cv, warmup_frames = parse_config()
        except ValueError as exc:
            messagebox.showerror("参数错误", str(exc))
            return
        if not port_var.get().strip():
            messagebox.showerror("串口错误", "请选择串口")
            return
        session = ValidationSession(expected_rate, expected_interval, min_frames, max_cv, stability_var.get(), warmup_frames)
        collector = SerialCollector(port_var.get().strip(), on_serial_line)
        collector.start()
        cloud_collector = CloudHealthCollector(cloud_url_var.get().strip(), on_cloud_health) if cloud_url_var.get().strip() else None
        if cloud_collector:
            cloud_collector.start()
        started_monotonic = time.monotonic()
        report_path = None
        start_button.configure(state="disabled")
        stop_button.configure(state="normal")
        status_var.set("采集中")
        add_log(f"[TEST] 开始，串口={port_var.get()}，计划 {duration_seconds:g} 秒")

    def finish_test() -> None:
        nonlocal collector, cloud_collector, report_path
        if collector:
            collector.stop()
            collector.join(timeout=1.0)
            if collector.error:
                add_log("[SERIAL ERROR] " + collector.error)
        if cloud_collector:
            cloud_collector.stop()
            cloud_collector.join(timeout=1.0)
        collector = None
        cloud_collector = None
        start_button.configure(state="normal")
        stop_button.configure(state="disabled")
        if session:
            report_dir = Path(__file__).resolve().parent / "reports" / datetime.now().strftime("%Y%m%d_%H%M%S")
            report_path = write_report(session, report_dir, {"port": port_var.get(), "mode": "serial_gui"})
            result = session.report()["overall"]
            status_var.set(f"完成：{result}")
            add_log(f"[REPORT] {report_path}")

    def stop_test() -> None:
        if collector:
            status_var.set("正在停止并生成报告...")
            finish_test()

    def export_existing() -> None:
        if report_path and report_path.exists():
            messagebox.showinfo("报告位置", str(report_path.parent))
        else:
            messagebox.showinfo("报告位置", "当前没有可导出的测试报告")

    def process_queue() -> None:
        nonlocal session
        while True:
            try:
                kind, payload = ui_queue.get_nowait()
            except queue.Empty:
                break
            if not session:
                continue
            if kind == "serial":
                events = session.add_line(payload)
                add_log(payload)
                for event in events:
                    if event["type"] == "error":
                        add_log("[CHECK] " + event["kind"] + ": " + event["line"])
            elif kind == "cloud":
                session.add_cloud_health(payload)
        if session:
            metrics = session.metrics()
            elapsed_var.set(f"{min(session.elapsed_seconds(), duration_seconds):.0f} / {duration_seconds:.0f} s")
            frame_var.set(str(metrics["frames"]))
            rms_var.set("-" if metrics["rms_mean"] is None else f"{metrics['rms_mean']:.4f} mm/s (CV {metrics['rms_cv_pct'] or 0:.2f}%)")
            temp_var.set("-" if metrics["temperature_mean_c"] is None else f"{metrics['temperature_mean_c']:.2f} °C")
            if collector and time.monotonic() - started_monotonic >= duration_seconds:
                finish_test()
        root.after(150, process_queue)

    def close() -> None:
        if collector:
            finish_test()
        root.destroy()

    controls = ttk.LabelFrame(root, text="测试配置")
    controls.pack(fill="x", padx=12, pady=10)
    fields = [
        ("串口", port_var), ("时长(s)", duration_var), ("期望采样率(Hz)", expected_rate_var),
        ("期望间隔(s)", expected_interval_var), ("最少帧数", min_frames_var), ("最大稳态CV(%)", max_cv_var),
        ("预热帧数", warmup_frames_var),
        ("云端地址", cloud_url_var),
    ]
    for index, (label, variable) in enumerate(fields):
        row, column = divmod(index, 4)
        ttk.Label(controls, text=label).grid(row=row, column=column * 2, padx=(8, 4), pady=6, sticky="w")
        if label == "串口":
            port_combo = ttk.Combobox(controls, textvariable=variable, width=12, state="readonly")
            port_combo.grid(row=row, column=column * 2 + 1, padx=(0, 8), pady=6, sticky="ew")
        else:
            ttk.Entry(controls, textvariable=variable, width=18).grid(row=row, column=column * 2 + 1, padx=(0, 8), pady=6, sticky="ew")
    ttk.Checkbutton(controls, text="启用静止RMS重复性判定", variable=stability_var).grid(row=2, column=0, columnspan=2, padx=8, pady=6, sticky="w")
    refresh_button = ttk.Button(controls, text="刷新串口", command=refresh_ports)
    refresh_button.grid(row=2, column=2, padx=8, pady=6, sticky="ew")
    start_button = ttk.Button(controls, text="开始测试", command=start_test)
    start_button.grid(row=2, column=3, padx=8, pady=6, sticky="ew")
    stop_button = ttk.Button(controls, text="停止并生成报告", command=stop_test, state="disabled")
    stop_button.grid(row=2, column=4, padx=8, pady=6, sticky="ew")
    export_button = ttk.Button(controls, text="查看最近报告", command=export_existing)
    export_button.grid(row=2, column=5, padx=8, pady=6, sticky="ew")
    for column in range(7):
        controls.columnconfigure(column, weight=1)

    metrics_frame = ttk.LabelFrame(root, text="实时指标")
    metrics_frame.pack(fill="x", padx=12, pady=(0, 10))
    for column, (label, variable) in enumerate([("状态", status_var), ("进度", elapsed_var), ("完成帧数", frame_var), ("RMS", rms_var), ("温度", temp_var)]):
        ttk.Label(metrics_frame, text=label).grid(row=0, column=column * 2, padx=(10, 4), pady=10, sticky="w")
        ttk.Label(metrics_frame, textvariable=variable, width=23).grid(row=0, column=column * 2 + 1, padx=(0, 10), pady=10, sticky="w")

    log_frame = ttk.LabelFrame(root, text="串口实时日志")
    log_frame.pack(fill="both", expand=True, padx=12, pady=(0, 12))
    log_text = tk.Text(log_frame, height=20, state="disabled", font=("Consolas", 10))
    log_text.pack(side="left", fill="both", expand=True)
    scrollbar = ttk.Scrollbar(log_frame, orient="vertical", command=log_text.yview)
    scrollbar.pack(side="right", fill="y")
    log_text.configure(yscrollcommand=scrollbar.set)

    refresh_ports()
    root.after(150, process_queue)
    root.protocol("WM_DELETE_WINDOW", close)
    root.mainloop()


def main() -> None:
    parser = argparse.ArgumentParser(description="VibroSense ESP32 validation station")
    parser.add_argument("--analyze-log", type=Path, help="Analyze a timestamped serial.log without opening the GUI")
    parser.add_argument("--output-dir", type=Path, default=Path("reports/offline"))
    parser.add_argument("--expected-rate", type=float, default=800.0)
    parser.add_argument("--expected-interval", type=float, default=60.0)
    parser.add_argument("--min-frames", type=int, default=3)
    parser.add_argument("--max-rms-cv", type=float, default=20.0)
    parser.add_argument("--warmup-frames", type=int, default=5)
    parser.add_argument("--no-stability", action="store_true")
    parser.add_argument("--web", action="store_true", help="Start the local browser UI")
    parser.add_argument("--tk", action="store_true", help="Start the optional Tkinter UI")
    parser.add_argument("--listen-host", default="127.0.0.1")
    parser.add_argument("--listen-port", type=int, default=8765)
    args = parser.parse_args()
    if args.analyze_log:
        report_path = analyze_log(args.analyze_log, args.output_dir, args)
        print(report_path)
        return
    if args.tk:
        run_gui()
    else:
        run_web(args.listen_host, args.listen_port)


if __name__ == "__main__":
    main()
