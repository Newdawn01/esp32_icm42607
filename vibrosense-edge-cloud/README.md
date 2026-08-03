# VibroSense Edge-Cloud

ESP32-S3 industrial vibration monitoring system, consolidated into one demonstrable project.

The project combines a real edge node with a cloud monitoring platform:

```text
ICM-42607-P -> ESP32-S3 edge DSP -> MQTT/EMQX -> Node.js -> InfluxDB
                                      |                  |
                                      +------------------+-> Vue 3 dashboard
```

## What is included

- `firmware/`: the implemented ESP32-S3 + ICM-42607-P node from the original edge project.
  It contains SPI FIFO sampling, FreeRTOS task separation, vibration DSP, temperature
  compensation, adaptive thresholds, local WebSocket dashboard, LittleFS history, OTA,
  AP provisioning, and MQTT JSON uplink.
- `cloud/backend/`: Node.js, MQTT, Socket.IO, REST API, JWT authentication, InfluxDB
  storage, alert handling, and the edge JSON protocol adapter.
- `cloud/frontend/`: Vue 3 + Element Plus + ECharts monitoring console.
- `deploy/`: EMQX, InfluxDB, backend, and Nginx Docker Compose deployment.
- `gateway/`: optional local gateway for LAN discovery and access to edge nodes.
- `docs/`: architecture, data contract, test evidence template, and resume wording.

## Unified data contract

The firmware publishes JSON messages using these topics:

```text
vibe/{device_id}/data
vibe/{device_id}/status
vibe/{device_id}/alarm
vibe/{device_id}/cmd       # cloud -> device
```

The backend normalizes the edge `data` payload into `rms`, `peak`, `temp`, `battery`,
`health`, and `status` fields used by the dashboard and InfluxDB. It also keeps support
for the earlier `vibration/+/feature`, `waveform`, and `fft` binary protocol from the
general platform.

## Build the firmware

```powershell
cd firmware
pio run
pio run -t upload
pio run -t uploadfs
```

Before deploying a device, set `MQTT_BROKER_HOST`, `MQTT_USERNAME`, `MQTT_PASSWORD`,
and a private six-digit `DEVICE_ADMIN_PASSWORD` through PlatformIO build flags or a
local, uncommitted PlatformIO override. The source tree contains no usable device
password or public broker configuration.

## Run the cloud platform

For a real local deployment with Docker Desktop:

```powershell
cd deploy
docker compose up -d --build
```

Open `http://127.0.0.1:8080` on Windows. Before starting Docker, copy `deploy/.env.example` to
`deploy/.env` and replace every placeholder. There is no hard-coded development account or
production secret. On a fresh EMQX instance, create an MQTT application user matching
`VIBROSENSE_MQTT_USERNAME` and `VIBROSENSE_MQTT_PASSWORD` in the EMQX Dashboard at
`http://127.0.0.1:18083` before starting edge devices.

For local backend development without environment variables, the default Mock workflow
remains available with `admin / admin123`; this fallback is disabled when `NODE_ENV=production`
or `MODE=real`.

For frontend-only development:

```powershell
cd cloud/frontend
npm install
npm run dev
```

For backend development without the containers, copy `cloud/backend/.env.example` to
`.env`, run the broker and InfluxDB separately, then start `npm start`.

## Verification path

1. Start the Docker stack and confirm `/api/health` reports the backend state.
2. Flash one edge node and connect it to the same MQTT broker.
3. Subscribe to `vibe/+/data` in EMQX and confirm a JSON feature message arrives.
4. Log into the dashboard and verify the device list, live values, history, and alerts.
5. Send `reboot` or a supported configuration update from the device detail page.

The exact verification checklist is in `docs/integration-test-checklist.md`.
