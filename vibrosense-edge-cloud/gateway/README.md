# 振动传感器本地网关

## 功能

- 自动扫描局域网内的所有振动传感器
- 在 `http://localhost:8080` 提供统一仪表盘
- 实时显示所有传感器数据（WebSocket）
- 支持历史数据查看

## 使用方法

### 方法 1：直接运行 Python 脚本

```bash
# 安装依赖
pip install -r requirements.txt

# 运行网关
python gateway.py
```

然后打开浏览器访问 `http://localhost:8080`

### 方法 2：打包成 exe（推荐）

```bash
# Windows
build.bat
```

打包完成后，双击 `dist\vibe-gateway.exe` 即可运行，无需安装 Python。

## 工作原理

```
客户电脑运行网关 → 自动扫描局域网 → 找到所有传感器
                → 在 localhost:8080 提供仪表盘
                → 客户访问 http://localhost:8080
```

## 优点

- **地址固定**：永远是 `http://localhost:8080`
- **自动发现**：不用找 IP，网关自动扫描
- **零安装**：打包成 exe 后，双击即可运行
- **跨平台**：Windows/Mac/Linux 都能用

## 文件结构

```
vibe-gateway/
├── gateway.py          # 网关主程序
├── index.html          # 仪表盘页面
├── requirements.txt    # Python 依赖
├── build.bat           # Windows 打包脚本
└── README.md           # 说明文档
```
