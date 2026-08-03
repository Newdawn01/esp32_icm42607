# Resume Project Entry

## Recommended title

**VibroSense: ESP32-S3 industrial vibration monitoring edge-cloud system**

## Resume bullets

- Built an ESP32-S3 + ICM-42607-P vibration edge node with FreeRTOS task separation,
  SPI FIFO acquisition, 800 Hz three-axis sampling, and on-device velocity RMS,
  kurtosis, acceleration peak, and displacement peak-to-peak extraction.
- Implemented a signal-processing pipeline with Butterworth high-pass filtering,
  temperature drift compensation, 3-sigma outlier rejection, EMA smoothing, adaptive
  baseline tracking, and delayed alarm confirmation to reduce false alarms.
- Delivered a complete MQTT-to-dashboard path using EMQX, Node.js, Socket.IO, InfluxDB,
  and Vue 3; added a protocol adapter that converts compact edge JSON into a stable
  telemetry contract for real-time visualization and historical queries.
- Added device control and operations: AP provisioning, local WebSocket UI, LittleFS
  history, NVS configuration, MQTT reboot/configuration commands, OTA update flow, and
  Docker Compose deployment with Nginx.

## What to quantify before publishing

- Measured sampling-rate error and DSP processing time.
- Measured active/sleep current and estimated battery life.
- Number of devices used in the dashboard test.
- MQTT-to-dashboard latency.
- Cache recovery behavior during a broker outage.
