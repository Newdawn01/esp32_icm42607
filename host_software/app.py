from flask import Flask, render_template, jsonify, request
from database import init_db, get_latest_features, get_device_latest, get_feature_history, get_all_device_addresses
from udp_server import start_udp_listener, send_command, latest_devices, latest_raw_buffers, device_lock, dsp, SENSITIVITY_MAP, diag
import numpy as np
import sys

app = Flask(__name__)


@app.route("/")
def index():
    return render_template("index.html")


@app.route("/api/devices")
def api_devices():
    with device_lock:
        devices = []    
        for addr, pkt in latest_devices.items():
            alarm = pkt.get("alarm_status", 0)
            if alarm == 0x03:
                level = "critical"
            elif alarm in (0x01, 0x02):
                level = "warning"
            else:
                level = "normal"

            devices.append({
                "address": addr,
                "rms": round(pkt["rms"], 4),
                "peak": round(pkt["peak"], 4),
                "pk_pk": round(pkt["pk_pk"], 4),
                "kurtosis": round(pkt["kurtosis"], 2),
                "battery": pkt["battery_level"],
                "alarm_status": alarm,
                "alarm_level": level,
                "sample_rate": pkt["sample_rate"],
                "axis_mode": pkt["axis_mode"],
            })
    return jsonify(devices)


@app.route("/api/device/<int:address>/history")
def api_device_history(address):
    hours = request.args.get("hours", 24, type=int)
    rows = get_feature_history(address, hours)
    data = []
    for r in rows:
        data.append({
            "timestamp": r[0],
            "rms": round(r[1], 4) if r[1] else 0,
            "peak": round(r[2], 4) if r[2] else 0,
            "pk_pk": round(r[3], 4) if r[3] else 0,
            "kurtosis": round(r[4], 2) if r[4] else 0,
            "alarm_status": r[5] if r[5] else 0,
        })
    return jsonify(data)


@app.route("/api/device/<int:address>/waveform")
def api_device_waveform(address):
    with device_lock:
        buffers = latest_raw_buffers.get(address, [])
    if not buffers:
        return jsonify({"error": "no data"}), 404

    latest = buffers[-1]
    raw = np.array(latest["raw_values"], dtype=np.int16)
    axis_mode = latest["axis_mode"]
    sample_rate = latest["sample_rate"]

    range_idx = 2
    sensitivity = SENSITIVITY_MAP.get(range_idx, 0.000244)

    if axis_mode == 3:
        z_data = raw[2::3]
    else:
        z_data = raw

    # 转换为 g 值（去均值后的物理量）
    g_data = (z_data.astype(np.float32) - np.mean(z_data.astype(np.float32))) * sensitivity

    features = dsp.compute_features(z_data, sensitivity)
    freqs, magnitudes = dsp.compute_fft(z_data, sensitivity, sample_rate)
    envelope, env_freqs, env_mags = dsp.compute_envelope(
        z_data, sensitivity, sample_rate)

    return jsonify({
        "features": features,
        "waveform": g_data.tolist()[:2000],
        "fft": {"freqs": freqs[:1000], "magnitudes": magnitudes[:1000]},
        "envelope": {
            "waveform": envelope[:2000],
            "freqs": env_freqs[:500],
            "magnitudes": env_mags[:500],
        },
        "sample_rate": sample_rate,
    })


@app.route("/api/command", methods=["POST"])
def api_command():
    body = request.json
    cmd = body.get("cmd")
    address = body.get("address", 0)

    # target_ip=None → 自动从 device_ips 查找 ESP32 的真实 IP
    if cmd == 0x03:
        expert = body.get("expert", False)
        send_command(None, 0x03, address, expert=expert)
    elif cmd == 0x04:
        rms_thr = body.get("rms_threshold", 5.0)
        kurt_thr = body.get("kurtosis_threshold", 6.0)
        send_command(None, 0x04, address,
                     rms_threshold=rms_thr, kurtosis_threshold=kurt_thr)
    elif cmd == 0x05:
        send_command(None, 0x05, address)
    else:
        return jsonify({"error": "unknown command"}), 400

    return jsonify({"status": "sent", "cmd": cmd})


@app.route("/api/diag")
def api_diag():
    return jsonify(diag)


if __name__ == "__main__":
    init_db()
    simulate = "--sim" in sys.argv
    start_udp_listener(simulate=simulate)
    if simulate:
        print("[WEB] ⚡ 模拟模式已启用！无需 ESP32 硬件即可测试")
    print("[WEB] 舰队看板启动: http://0.0.0.0:5000")
    app.run(host="0.0.0.0", port=5000, debug=False)
