"""
振动传感器本地网关 - 系统托盘版（修复版）
"""

import asyncio
import json
import time
import struct
import socket
import threading
import webbrowser
from pathlib import Path
from typing import Dict, Set
from dataclasses import dataclass

try:
    import websockets
    from aiohttp import web
    import pystray
    from PIL import Image, ImageDraw
except ImportError:
    print("请安装依赖: pip install websockets aiohttp pystray Pillow")
    exit(1)


# =====================================================
# 数据结构
# =====================================================

@dataclass
class Sensor:
    ip: str
    name: str = ""
    mac: str = ""
    firmware: str = ""
    online: bool = False
    ws: object = None


# =====================================================
# 全局状态
# =====================================================

sensors: Dict[str, Sensor] = {}
ws_clients: Set[web.WebSocketResponse] = set()
sensor_tasks: Dict[str, asyncio.Task] = {}


# =====================================================
# 图标
# =====================================================

def create_icon_image():
    size = 64
    image = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    for i in range(size):
        ratio = i / size
        r = int(102 * (1 - ratio) + 118 * ratio)
        g = int(126 * (1 - ratio) + 75 * ratio)
        b = int(234 * (1 - ratio) + 162 * ratio)
        draw.ellipse([i//2, i//2, size-i//2-1, size-i//2-1], fill=(r, g, b, 255))
    import math
    center_y = size // 2
    points = []
    for x in range(12, 52):
        y = center_y + int(8 * math.sin((x - 12) / 40 * 6.28))
        points.append((x, y))
    for i in range(len(points) - 1):
        draw.line([points[i], points[i+1]], fill=(255, 255, 255, 255), width=3)
    return image


# =====================================================
# 网络工具
# =====================================================

def get_subnet():
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return '.'.join(ip.split('.')[:3])
    except:
        return "192.168.1"


# =====================================================
# 扫描传感器
# =====================================================

async def scan_sensors():
    subnet = get_subnet()
    print(f"[*] 扫描子网: {subnet}.x")

    import aiohttp
    found = []

    async def check(ip):
        try:
            async with aiohttp.ClientSession() as session:
                async with session.get(f"http://{ip}/api/status", timeout=aiohttp.ClientTimeout(total=1)) as resp:
                    if resp.status == 200:
                        data = await resp.json()
                        if "device_addr" in data:
                            return (ip, data)
        except:
            pass
        return None

    # 并发扫描
    tasks = [check(f"{subnet}.{i}") for i in range(1, 255)]
    results = await asyncio.gather(*tasks)
    for r in results:
        if r:
            found.append(r)

    print(f"[*] 发现 {len(found)} 个传感器")

    for ip, data in found:
        if ip not in sensors:
            sensors[ip] = Sensor(ip=ip)
        s = sensors[ip]
        s.name = data.get("device_name", f"sensor-{ip}")
        s.mac = data.get("device_addr", "")
        s.firmware = data.get("firmware_version", "")
        s.online = True
        s.last_seen = time.time()
        print(f"[SCAN] 传感器 {ip}: device_addr={s.mac} (type={type(s.mac).__name__})")

    return found


# =====================================================
# 连接传感器 WebSocket
# =====================================================

async def connect_sensor(ip: str):
    """连接传感器并转发数据给所有客户端"""
    while True:
        try:
            print(f"[WS] 尝试连接传感器 {ip}...")
            async with websockets.connect(f"ws://{ip}/ws") as ws:
                sensors[ip].ws = ws
                print(f"[+] 已连接传感器: {ip}")

                async for message in ws:
                    if isinstance(message, bytes) and len(message) >= 53:
                        # 解析二进制数据并添加 IP 信息
                        data = parse_binary_packet(message)
                        if data:
                            data['ip'] = ip
                            data['name'] = sensors.get(ip, Sensor(ip=ip)).name
                            print(f"[WS] 收到 {ip} 数据: vel={data['velocity_x']:.2f}, 客户端={len(ws_clients)}")
                            # 转发给所有客户端
                            for client in list(ws_clients):
                                try:
                                    await client.send_str(json.dumps(data))
                                except:
                                    ws_clients.discard(client)
                    elif isinstance(message, str):
                        # JSON 消息：添加传感器 IP 信息
                        try:
                            msg = json.loads(message)
                            msg['ip'] = ip
                            for client in list(ws_clients):
                                try:
                                    await client.send_str(json.dumps(msg))
                                except:
                                    ws_clients.discard(client)
                        except:
                            pass
        except Exception as e:
            print(f"[-] 传感器 {ip} 断开: {e}")
            if ip in sensors:
                sensors[ip].ws = None
                sensors[ip].online = False
        
        print(f"[WS] 5 秒后重连 {ip}...")
        await asyncio.sleep(5)


async def connect_all_sensors():
    """连接所有传感器"""
    while True:
        for ip, s in list(sensors.items()):
            if s.online:
                # 检查任务是否存在且还在运行
                task = sensor_tasks.get(ip)
                if task is None or task.done():
                    sensor_tasks[ip] = asyncio.create_task(connect_sensor(ip))
                    print(f"[TASK] 启动传感器 {ip} 的 WebSocket 任务")
        await asyncio.sleep(5)


# =====================================================
# 二进制数据解析
# =====================================================

def parse_binary_packet(data: bytes):
    """解析传感器二进制数据包（53 字节）"""
    if len(data) < 53:
        return None

    try:
        import struct
        header = struct.unpack_from('<I', data, 0)[0]
        if header != 0x5549A54D:
            return None

        cmd = data[4]
        if cmd != 0x10:
            return None

        return {
            'type': 'sensor_data',
            'device_addr': data[5],
            'alarm': data[6],
            'velocity_x': round(struct.unpack_from('<f', data, 8)[0], 3),
            'velocity_y': round(struct.unpack_from('<f', data, 12)[0], 3),
            'velocity_z': round(struct.unpack_from('<f', data, 16)[0], 3),
            'kurtosis_x': round(struct.unpack_from('<f', data, 20)[0], 2),
            'kurtosis_y': round(struct.unpack_from('<f', data, 24)[0], 2),
            'kurtosis_z': round(struct.unpack_from('<f', data, 28)[0], 2),
            'accel_peak_x': round(struct.unpack_from('<f', data, 32)[0], 4),
            'accel_peak_y': round(struct.unpack_from('<f', data, 36)[0], 4),
            'accel_peak_z': round(struct.unpack_from('<f', data, 40)[0], 4),
            'disp_p2p_x': round(struct.unpack_from('<f', data, 44)[0], 1),
            'disp_p2p_y': round(struct.unpack_from('<f', data, 48)[0], 1),
            'disp_p2p_z': round(struct.unpack_from('<f', data, 52)[0], 1),
        }
    except:
        return None


# =====================================================
# 路由
# =====================================================

async def handle_index(request):
    html_path = Path(__file__).parent / "index.html"
    if html_path.exists():
        return web.FileResponse(html_path)
    return web.Response(text="index.html not found", status=404)


async def handle_sensors(request):
    result = []
    for ip, s in sensors.items():
        result.append({
            "ip": s.ip,
            "name": s.name,
            "mac": s.mac,
            "firmware": s.firmware,
            "online": s.online,
        })
    return web.json_response(result)


async def handle_scan(request):
    await scan_sensors()
    return web.json_response({"status": "ok", "count": len(sensors)})


async def proxy_api(request):
    """代理传感器 API（普通请求，非文件上传）"""
    ip = request.match_info["ip"]
    path = request.match_info.get("path", "")

    if ip not in sensors:
        return web.json_response({"error": "sensor not found"}, status=404)

    # OTA 和文件上传走专用接口
    if path in ("api/ota", "api/fs-upload"):
        return await handle_ota_proxy(request)

    import aiohttp
    try:
        target_url = f"http://{ip}/{path}"
        if request.query_string:
            target_url += f"?{request.query_string}"

        body = await request.read()
        headers = {}
        ct = request.headers.get('Content-Type')
        if ct:
            headers['Content-Type'] = ct
        admin_password = request.headers.get('X-Admin-Password')
        if admin_password:
            headers['X-Admin-Password'] = admin_password

        async with aiohttp.ClientSession() as session:
            async with session.request(
                request.method, target_url, data=body, headers=headers,
                timeout=aiohttp.ClientTimeout(total=60)
                ) as resp:
                resp_body = await resp.read()
                return web.Response(
                    body=resp_body,
                    status=resp.status,
                    content_type=resp.headers.get('Content-Type', 'text/html'),
                    headers={'Access-Control-Allow-Origin': '*'}
                )
    except Exception as e:
        return web.json_response({"error": str(e)}, status=500)


async def handle_ota_proxy(request):
    """OTA 固件/网页上传专用代理 — 流式转发，大文件支持"""
    ip = request.match_info["ip"]
    path = request.match_info.get("path", "")
    target_url = f"http://{ip}/{path}"

    import aiohttp

    # 读取 multipart body（流式，不全部加载到内存）
    reader = await request.multipart()
    fields = {}       # 普通字段
    file_field = None  # 文件字段

    while True:
        field = await reader.next()
        if field is None:
            break
        if field.filename:
            # 文件字段 — 读取原始数据
            file_data = await field.read()
            file_field = {
                'name': field.name,
                'filename': field.filename,
                'content_type': field.content_type,
                'data': file_data,
            }
        else:
            # 普通字段
            value = await field.value()
            fields[field.name] = value

    if not file_field:
        return web.json_response({"error": "no file uploaded"}, status=400)

    # 构建 multipart/form-data 发送给传感器
    import io
    from aiohttp import FormData

    form = FormData()
    for name, value in fields.items():
        form.add_field(name, value)
    form.add_field(
        file_field['name'],
        file_field['data'],
        filename=file_field['filename'],
        content_type=file_field['content_type'] or 'application/octet-stream',
    )

    print(f"[OTA] 上传固件到 {ip}: {file_field['filename']} ({len(file_field['data'])} bytes)")

    try:
        async with aiohttp.ClientSession() as session:
            headers = {}
            admin_password = request.headers.get('X-Admin-Password')
            if admin_password:
                headers['X-Admin-Password'] = admin_password
            async with session.post(
                target_url,
                data=form,
                headers=headers,
                timeout=aiohttp.ClientTimeout(total=300)  # 5 分钟超时
            ) as resp:
                resp_body = await resp.read()
                print(f"[OTA] 传感器 {ip} 响应: {resp.status}")
                return web.Response(
                    body=resp_body,
                    status=resp.status,
                    content_type=resp.headers.get('Content-Type', 'text/plain'),
                    headers={'Access-Control-Allow-Origin': '*'}
                )
    except Exception as e:
        print(f"[OTA] 上传失败: {e}")
        return web.json_response({"error": str(e)}, status=500)


async def websocket_handler(request):
    """WebSocket - 转发传感器数据"""
    ws = web.WebSocketResponse()
    await ws.prepare(request)

    ws_clients.add(ws)
    print(f"[+] 客户端连接，当前 {len(ws_clients)} 个")

    try:
        async for msg in ws:
            pass  # 客户端消息暂不处理
    finally:
        ws_clients.discard(ws)
        print(f"[-] 客户端断开，剩余 {len(ws_clients)} 个")

    return ws


# =====================================================
# 主程序
# =====================================================

def run_server():
    loop = asyncio.new_event_loop()
    asyncio.set_event_loop(loop)

    app = web.Application()
    app.router.add_get("/", handle_index)
    app.router.add_get("/api/sensors", handle_sensors)
    app.router.add_get("/api/scan", handle_scan)
    app.router.add_route("*", "/proxy/{ip}/{path:.*}", proxy_api)
    app.router.add_get("/ws", websocket_handler)

    # 启动后台任务
    async def start(app):
        asyncio.create_task(scan_sensors())
        asyncio.create_task(connect_all_sensors())

    app.on_startup.append(start)

    web.run_app(app, host="0.0.0.0", port=8080, print=None)


def main():
    print("=" * 50)
    print("  振动传感器本地网关")
    print("=" * 50)
    print(f"[*] 启动网关: http://localhost:8080")
    print("[*] 系统托盘已启动")
    print("=" * 50)

    # 启动 Web 服务器
    server_thread = threading.Thread(target=run_server, daemon=True)
    server_thread.start()

    time.sleep(2)
    webbrowser.open("http://localhost:8080")

    # 系统托盘
    image = create_icon_image()
    menu = pystray.Menu(
        pystray.MenuItem("打开仪表盘", lambda i, item: webbrowser.open("http://localhost:8080")),
        pystray.MenuItem("退出", lambda i, item: (i.stop(), __import__('sys').exit(0)))
    )
    icon = pystray.Icon("vibe-gateway", image, "振动传感器网关", menu)
    icon.run()


if __name__ == "__main__":
    main()
