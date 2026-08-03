# VibroSense 完整项目包

## 项目位置

- 主项目：`vibrosense-edge-cloud/`
- 固件：`vibrosense-edge-cloud/firmware/`
- 云端平台：`vibrosense-edge-cloud/cloud/`
- Docker 部署：`vibrosense-edge-cloud/deploy/`
- 网关：`vibrosense-edge-cloud/gateway/`
- 验证测试站：`vibrosense-edge-cloud/tools/validation-station/`
- 最新 20 分钟验证报告：`vibrosense-edge-cloud/tools/validation-station/reports/20260802_224723/`

## 启动验证测试站

```powershell
cd tools/validation-station
Set-ExecutionPolicy -Scope Process Bypass
./run.ps1
```

打开 `http://127.0.0.1:8765/`。测试时长可以直接填写任意正整数秒，
`1200` 不是固定值，只是上次测试配置。测试开始后参数会锁定，测试结束后
会自动生成 `serial.log`、`frames.csv`、`report.json` 和 `report.html`。

## 启动云端平台

```powershell
cd deploy
docker compose up -d --build
```

云端地址为 `http://127.0.0.1:8080`。启动前请在 `deploy/.env` 中配置管理员密码、JWT
密钥、MQTT/InfluxDB 凭据和 OTA 公网地址；项目不再内置默认账号和默认密钥。

## 编译和烧录固件

```powershell
cd firmware
pio run
pio run -t upload
pio run -t uploadfs
```

当前验证固件为 `v5.1`，验证测试保持 12 秒采样间隔；正式低功耗测试前再按
生产配置恢复间隔，并重新进行长时间测试。

## 打包说明

压缩包包含源代码、配置模板、部署文件、测试站、单元测试和最新验证报告。
PlatformIO 构建目录、Python 虚拟环境、前端 `node_modules` 和旧的临时报告不
放入包内，这些内容应在目标电脑上按 README 重新生成。
