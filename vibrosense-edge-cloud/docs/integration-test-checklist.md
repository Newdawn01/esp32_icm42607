# Integration Test Checklist

Record date, firmware version, broker address, and board ID before testing.

## Edge

- [ ] PlatformIO firmware build succeeds.
- [ ] Device boots and reports the ICM-42607-P identity.
- [ ] A sampling window completes at the configured rate.
- [ ] Local dashboard shows velocity, kurtosis, peak, displacement, temperature, and alarm.
- [ ] `vibe/{id}/data` arrives at EMQX.
- [ ] `vibe/{id}/status` arrives at EMQX.

## Cloud

- [ ] `npm run test:protocol` passes in `cloud/backend`.
- [ ] `/api/health` responds with MQTT and InfluxDB status.
- [ ] Node.js receives and normalizes edge JSON data.
- [ ] InfluxDB contains a `telemetry` point for the device.
- [ ] Vue dashboard updates through Socket.IO.
- [ ] History endpoint returns real points after multiple samples.
- [ ] Alarm event appears in the alert center.
- [ ] Reboot command reaches `vibe/{id}/cmd`.
- [ ] Supported configuration update is persisted to device NVS.

## Evidence to keep

- Serial log showing sampling and MQTT publish.
- EMQX subscription screenshot or captured topic/payload.
- `/api/health` response.
- Dashboard screenshot with the real device ID.
- InfluxDB query result.
- Command round-trip log.
