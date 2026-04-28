import socket
import struct
import threading
import time
import math
import random
from dsp_engine import DSPEngine
from database import insert_feature, insert_raw

UPLINK_HEADER = 0x5549A54D
DOWNLINK_HEADER = 0x4DA54955

PACKET_TYPE_RAW = 0x01
PACKET_TYPE_FEATURE = 0x02
PACKET_RETRANSMIT_FLAG = 0x80

ALARM_STATUS_NORMAL = 0x00
ALARM_STATUS_RMS_WARN = 0x01
ALARM_STATUS_KURT_WARN = 0x02
ALARM_STATUS_CRITICAL = 0x03

ALARM_LABELS = {
    0x00: "正常",
    0x01: "RMS超标",
    0x02: "峭度超标",
    0x03: "紧急报警",
}

SENSITIVITY_MAP = {
    0: 0.000061,
    1: 0.000122,
    2: 0.000244,
    3: 0.000488,
}

LISTEN_PORT = 8234

# ----------------------------------------------------
# 包头格式（与 ESP32 #pragma pack(push,1) 严格对齐）
# ----------------------------------------------------
# ESP32 结构体字节布局（pack=1，无自动填充）：
#   offset 0-3:   uint32_t header       (I, 4字节)
#   offset 4-5:   uint16_t length       (H, 2字节)
#   offset 6:     uint8_t  cmd          (B, 1字节)
#   offset 7:     uint8_t  address      (B, 1字节)
#   offset 8-9:   uint16_t seq_num      (H, 2字节)
#   offset 10:    uint8_t  packet_type  (B, 1字节)
#   offset 11-12: uint16_t sample_rate  (H, 2字节) ← 关键！pack(1)允许非对齐
#   offset 13:    uint8_t  axis_mode    (B, 1字节)
#   offset 14:    uint8_t  battery      (B, 1字节)
#   offset 15:    uint8_t  reserved     (B, 1字节)
#   总计 16 字节
#
# ⚠️ 之前的错误：用了 '<IHBBHBBHBB'
#    那个格式把 offset 11 的 uint16_t sample_rate 拆成了两个 uint8_t！
#    正确格式：'<IHBBHBHBBB'
HEADER_FORMAT = '<IHBBHBHBBB'
HEADER_SIZE = struct.calcsize(HEADER_FORMAT)  # = 16

# FeaturePayload 布局（pack=1，共 24 字节）：
#   offset 0-3:   float rms           (f, 4字节)
#   offset 4-7:   float peak          (f, 4字节)
#   offset 8-11:  float pk_pk         (f, 4字节)
#   offset 12-15: float kurtosis      (f, 4字节)
#   offset 16:    uint8 battery_level (B, 1字节)
#   offset 17:    uint8 alarm_status  (B, 1字节)
#   offset 18-23: uint8 _reserved[6]  (6x padding)
# 总计 24 字节
PAYLOAD_FORMAT = '<ffffBB6s'
PAYLOAD_SIZE = struct.calcsize(PAYLOAD_FORMAT)  # = 24

# FeatureDataPacket 总大小 = 16(头) + 24(载荷) + 2(尾) = 42
FEATURE_PACKET_SIZE = HEADER_SIZE + PAYLOAD_SIZE + 2

dsp = DSPEngine()

latest_devices = {}
latest_raw_buffers = {}
device_lock = threading.Lock()

# 记住每个设备的当前模式（edge / expert）
device_modes = {}

# 连续超标计数器：address → 连续超标次数
alarm_consecutive_counts = {}

# ----------------------------------------------------
# 记住每个 ESP32 节点的真实 IP 地址
# ----------------------------------------------------
# 之前指令发不出去的根因：Python 把指令发到了 192.168.1.196
# 但那是电脑自己的 IP！ESP32 的 IP 是 DHCP 分配的，不一样！
# 现在从收到的 UDP 包中提取 ESP32 的真实 IP 并记住，
# 发指令时用真实 IP，指令就能到达 ESP32 了。
device_ips = {}

# 诊断计数器
diag = {
    "total_received": 0,
    "parse_ok": 0,
    "parse_fail": 0,
    "header_mismatch": 0,
    "too_short": 0,
    "last_error": "",
    "last_raw_hex": "",
}


def parse_feature_packet(data):
    """
    解析特征短包 (FeatureDataPacket)
    包头16字节 + FeaturePayload 24字节 + tail 2字节 = 42字节
    """
    if len(data) < FEATURE_PACKET_SIZE:
        diag["too_short"] += 1
        diag["last_error"] = f"特征包太短: {len(data)} < {FEATURE_PACKET_SIZE}"
        return None

    try:
        header, length, cmd, address, seq_num, packet_type, \
            sample_rate, axis_mode, battery, reserved = struct.unpack_from(
                HEADER_FORMAT, data, 0)
    except struct.error as e:
        diag["parse_fail"] += 1
        diag["last_error"] = f"包头解析失败: {e}"
        return None

    if header != UPLINK_HEADER:
        diag["header_mismatch"] += 1
        diag["last_error"] = f"包头不匹配: 0x{header:08X}"
        return None

    try:
        rms, peak, pk_pk, kurtosis, battery_level, alarm_status, _ = \
            struct.unpack_from(PAYLOAD_FORMAT, data, HEADER_SIZE)
    except struct.error as e:
        diag["parse_fail"] += 1
        diag["last_error"] = f"载荷解析失败: {e}"
        return None

    tail = struct.unpack_from('<H', data, HEADER_SIZE + PAYLOAD_SIZE)[0]

    diag["parse_ok"] += 1

    return {
        "header": header,
        "length": length,
        "cmd": cmd,
        "address": address,
        "seq_num": seq_num,
        "packet_type": packet_type,
        "sample_rate": sample_rate,
        "axis_mode": axis_mode,
        "battery": battery,
        "rms": rms,
        "peak": peak,
        "pk_pk": pk_pk,
        "kurtosis": kurtosis,
        "battery_level": battery_level,
        "alarm_status": alarm_status,
        "tail": tail,
    }


def parse_raw_packet(data):
    """
    解析原始波形长包 (IndustrialDataPacket)
    包头16字节 + 动态数据域 + 2字节尾
    """
    if len(data) < HEADER_SIZE + 2:
        diag["too_short"] += 1
        return None

    try:
        header, length, cmd, address, seq_num, packet_type, \
            sample_rate, axis_mode, battery, reserved = struct.unpack_from(
                HEADER_FORMAT, data, 0)
    except struct.error as e:
        diag["parse_fail"] += 1
        diag["last_error"] = f"波形包头解析失败: {e}"
        return None

    if header != UPLINK_HEADER:
        diag["header_mismatch"] += 1
        return None

    data_bytes = length
    if len(data) < HEADER_SIZE + data_bytes + 2:
        diag["too_short"] += 1
        return None

    raw_bytes = data[HEADER_SIZE:HEADER_SIZE + data_bytes]
    tail = struct.unpack_from('<H', data, HEADER_SIZE + data_bytes)[0]

    num_int16 = data_bytes // 2
    try:
        raw_values = struct.unpack_from(f'<{num_int16}h', raw_bytes)
    except struct.error:
        raw_values = ()

    diag["parse_ok"] += 1

    return {
        "header": header,
        "length": length,
        "cmd": cmd,
        "address": address,
        "seq_num": seq_num,
        "packet_type": packet_type,
        "sample_rate": sample_rate,
        "axis_mode": axis_mode,
        "battery": battery,
        "raw_values": raw_values,
        "tail": tail,
    }


def build_command(cmd, address=0, **kwargs):
    """构建下行指令包"""
    buf = bytearray(16)
    struct.pack_into('<I', buf, 0, DOWNLINK_HEADER)
    struct.pack_into('<H', buf, 4, 0x0001)
    struct.pack_into('<B', buf, 6, cmd)
    struct.pack_into('<B', buf, 7, address)

    if cmd == 0x03:
        mode = kwargs.get('expert', 0)
        struct.pack_into('<B', buf, 7, 1 if mode else 0)
    elif cmd == 0x04:
        rms_thr = kwargs.get('rms_threshold', 5.0)
        kurt_thr = kwargs.get('kurtosis_threshold', 6.0)
        struct.pack_into('<f', buf, 7, rms_thr)
        struct.pack_into('<f', buf, 11, kurt_thr)
    elif cmd == 0x05:
        auto_mode = kwargs.get('auto_mode', 1)
        struct.pack_into('<B', buf, 7, 1 if auto_mode else 0)

    return bytes(buf)


def send_command(target_ip, cmd, address=0, **kwargs):
    """
    发送下行指令到 ESP32
    target_ip: 如果为 None，自动从 device_ips 查找 ESP32 的真实 IP
    """
    if target_ip is None and address in device_ips:
        target_ip = device_ips[address][0]
    elif target_ip is None:
        target_ip = "192.168.1.196"
        print(f"[CMD] ⚠️ 未找到节点{address}的IP，使用默认{target_ip}")

    pkt = build_command(cmd, address, **kwargs)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.sendto(pkt, (target_ip, LISTEN_PORT))
    sock.close()
    print(f"[CMD] 已发送指令 0x{cmd:02X} → {target_ip}:{LISTEN_PORT} (节点{address})")


def handle_packet(data, addr):
    """处理收到的 UDP 数据包"""
    diag["total_received"] += 1
    diag["last_raw_hex"] = data[:20].hex()

    # 记住发送方的 IP 地址（这就是 ESP32 的真实 IP！）
    esp_ip = addr[0]
    esp_port = addr[1]

    if len(data) < HEADER_SIZE:
        diag["too_short"] += 1
        return

    try:
        header = struct.unpack_from('<I', data, 0)[0]
    except struct.error:
        return

    if header != UPLINK_HEADER:
        diag["header_mismatch"] += 1
        return

    # packet_type 在 offset 10（不是 9！）
    packet_type_raw = struct.unpack_from('<B', data, 10)[0]
    base_type = packet_type_raw & 0x7F

    if base_type == PACKET_TYPE_FEATURE:
        pkt = parse_feature_packet(data)
        if pkt is None:
            return

        alarm_label = ALARM_LABELS.get(pkt["alarm_status"], "未知")
        print(f"[FEATURE] 节点{pkt['address']:03d} | "
              f"RMS:{pkt['rms']:.4f} | Peak:{pkt['peak']:.4f} | "
              f"Pk-Pk:{pkt['pk_pk']:.4f} | Kurtosis:{pkt['kurtosis']:.2f} | "
              f"报警:{alarm_label}")

        insert_feature(
            pkt["address"], pkt["seq_num"],
            pkt["rms"], pkt["peak"], pkt["pk_pk"], pkt["kurtosis"],
            pkt["battery_level"], pkt["alarm_status"],
            pkt["sample_rate"], pkt["axis_mode"]
        )

        # 连续超标计数
        raw_alarm = pkt["alarm_status"]
        addr = pkt["address"]
        if raw_alarm > 0:
            alarm_consecutive_counts[addr] = alarm_consecutive_counts.get(addr, 0) + 1
        else:
            alarm_consecutive_counts[addr] = 0

        with device_lock:
            latest_devices[pkt["address"]] = pkt
            device_ips[pkt["address"]] = (esp_ip, esp_port)

    elif base_type == PACKET_TYPE_RAW:
        pkt = parse_raw_packet(data)
        if pkt is None:
            return

        print(f"[RAW] 节点{pkt['address']:03d} | seq:{pkt['seq_num']} | "
              f"{len(pkt['raw_values'])} samples")

        insert_raw(
            pkt["address"], pkt["seq_num"],
            pkt["sample_rate"], pkt["axis_mode"],
            data[HEADER_SIZE:HEADER_SIZE + pkt["length"]]
        )

        with device_lock:
            device_ips[pkt["address"]] = (esp_ip, esp_port)
            if pkt["address"] not in latest_raw_buffers:
                latest_raw_buffers[pkt["address"]] = []
            latest_raw_buffers[pkt["address"]].append(pkt)
            if len(latest_raw_buffers[pkt["address"]]) > 50:
                latest_raw_buffers[pkt["address"]] = \
                    latest_raw_buffers[pkt["address"]][-50:]


def simulate_data():
    """
    模拟数据生成器——没有 ESP32 硬件时也能测试上位机！
    每 3 秒生成一个特征短包，模拟 3 台设备的振动数据
    """
    print("[SIM] 模拟模式启动！生成 3 台虚拟设备数据")
    seq = [0, 0, 0]
    addresses = [1, 2, 5]

    while True:
        for idx, addr in enumerate(addresses):
            seq[idx] += 1

            # 模拟振动特征：正弦波 + 随机噪声
            t = time.time()
            base_rms = 0.5 + 0.3 * math.sin(t * 0.1 + idx)
            rms = base_rms + random.gauss(0, 0.02)
            peak = rms * 1.414 + random.gauss(0, 0.01)
            pk_pk = peak * 2.0 + random.gauss(0, 0.02)
            kurtosis = 3.0 + random.gauss(0, 0.3)

            # 设备5偶尔触发报警
            alarm = ALARM_STATUS_NORMAL
            if addr == 5 and random.random() < 0.15:
                kurtosis = 7.0 + random.gauss(0, 0.5)
                alarm = ALARM_STATUS_KURT_WARN
                if random.random() < 0.3:
                    rms = 5.5 + random.gauss(0, 0.2)
                    alarm = ALARM_STATUS_CRITICAL

            # 按照与 ESP32 完全相同的 pack(1) 格式构建数据包
            buf = bytearray(FEATURE_PACKET_SIZE)

            # 包头 (16 字节)
            struct.pack_into('<I', buf, 0, UPLINK_HEADER)
            struct.pack_into('<H', buf, 4, PAYLOAD_SIZE)
            struct.pack_into('<B', buf, 6, 0x10)
            struct.pack_into('<B', buf, 7, addr)
            struct.pack_into('<H', buf, 8, seq[idx])
            struct.pack_into('<B', buf, 10, PACKET_TYPE_FEATURE)
            struct.pack_into('<H', buf, 11, 26667)
            struct.pack_into('<B', buf, 13, 3)
            struct.pack_into('<B', buf, 14, 85 + random.randint(0, 15))
            struct.pack_into('<B', buf, 15, 0)

            # 载荷 (24 字节)
            struct.pack_into('<f', buf, 16, rms)
            struct.pack_into('<f', buf, 20, peak)
            struct.pack_into('<f', buf, 24, pk_pk)
            struct.pack_into('<f', buf, 28, kurtosis)
            struct.pack_into('<B', buf, 32, 85 + random.randint(0, 15))
            struct.pack_into('<B', buf, 33, alarm)

            # 尾部 (2 字节)
            struct.pack_into('<H', buf, HEADER_SIZE + PAYLOAD_SIZE, 0xA5A5)

            handle_packet(bytes(buf), ("127.0.0.1", 0))

        time.sleep(3)


def udp_listener():
    """UDP 监听线程"""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", LISTEN_PORT))
    sock.settimeout(1.0)
    print(f"[UDP] 监听端口 {LISTEN_PORT}")

    while True:
        try:
            data, addr = sock.recvfrom(2048)
            handle_packet(data, addr)
        except socket.timeout:
            continue
        except Exception as e:
            print(f"[UDP] 错误: {e}")


def start_udp_listener(simulate=False):
    t = threading.Thread(target=udp_listener, daemon=True)
    t.start()
    if simulate:
        t2 = threading.Thread(target=simulate_data, daemon=True)
        t2.start()
    return t
