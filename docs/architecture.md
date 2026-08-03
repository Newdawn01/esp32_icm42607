# Architecture

## Responsibilities

### Edge node

The ESP32 owns time-sensitive work: sensor control, FIFO acquisition, filtering,
temperature compensation, feature extraction, alarm evaluation, local persistence,
and a local browser UI. This keeps raw sampling independent from network latency.

### Cloud platform

EMQX provides pub/sub transport. Node.js normalizes device messages, writes the compact
telemetry fields to InfluxDB, pushes live updates through Socket.IO, evaluates server
side thresholds, and exposes authenticated REST endpoints. Vue renders fleet status,
history, waveform/FFT data when available, configuration, commands, and OTA operations.

## Why this merge is stronger

The edge project demonstrates embedded depth and signal-processing decisions. The general
project demonstrates platform breadth. The adapter in
`cloud/backend/src/services/edgeProtocol.js` is the integration boundary: the dashboard
does not need to know whether data came from the implemented JSON edge node or the older
binary protocol.

## Control path

```text
Vue -> POST /api/nodes/:id/cmd -> Node.js -> vibe/{id}/cmd -> ESP32
Vue -> POST /api/nodes/:id/config -> Node.js -> update_config -> NVS
```

The current firmware accepts reboot, factory reset, sampling interval, acquisition
duration, velocity threshold, and kurtosis threshold updates over MQTT. Unsupported
keys are logged on the device instead of being silently applied.
