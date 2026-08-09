# Network Recovery Plug — ESP32-S3 Smart Plug / Network Watchdog

A compact smart plug that powers and **automatically recovers** network devices
(router, switch, ONT/modem, access point). The ESP32 drives a relay that cuts
and restores power to the attached device.

The device is an **out-of-band recovery controller**: even when the router,
switch and Internet are completely dead, the ESP32 stays powered and lets you
power-cycle the target through its own **Wi-Fi SoftAP**. **No cloud, ever.**

- MCU: **ESP32-S3-WROOM-1 N16R8** (16 MB flash, 8 MB PSRAM)
- Stack: **ESP-IDF 5.2.1**, **100% C (C11)**, PlatformIO
- OTA-capable partition table (dual slot + rollback)
- License: **MIT** — third-party components keep their own licenses: the
  vendored **cJSON** in `lib/cjson/` is MIT, the firmware links against
  **ESP-IDF** (Apache-2.0) and lwIP (BSD).

<p>
  <a href="doc/screenshots/status.png"><img src="doc/screenshots/status.png" alt="Status tab of the web UI: relay state, ON/OFF/REBOOT controls, watchdog and connectivity overview" width="280"></a>
  <a href="doc/screenshots/config.png"><img src="doc/screenshots/config.png" alt="Config tab: device name, boot policy, SoftAP, STA, HTTPS auth and MQTT settings" width="280"></a>
  <a href="doc/screenshots/watchdog.png"><img src="doc/screenshots/watchdog.png" alt="Watchdog tab: thresholds, rate limiting and probe editor" width="280"></a>
  <a href="doc/screenshots/events.png"><img src="doc/screenshots/events.png" alt="Events tab: persistent event log" width="280"></a>
</p>

---

## 1. Hardware & pinout

| Pin | Function          | Notes                                          |
|-----|-------------------|------------------------------------------------|
| 4   | RELAY             | Active high → target powered. Drive via transistor/MOSFET (GPIO cannot source relay coil current) |
| 5   | USER_BUTTON       | Active low, internal pull-up                   |
| 6   | STATUS_LED        | Active high                                    |

All pins are configurable in **`include/config.h`** — nothing is hard-coded in
the application code.

Assumptions:

- `RELAY ON` = target device powered; `RELAY OFF` = target device off.
- The ESP32 has a **separate supply** (e.g. 5 V USB/power adapter) so it stays
  alive while the relay is off.
- The relay is a **normally-open** contact (energize to power the target), so a
  total ESP32 failure does not leave the target powered — and the boot policy
  (`always_on` by default) re-powers the target on every boot.

No current/energy measurement is implemented (the design leaves room for it).

---

## 2. Build & flash

Requires PlatformIO (`pip install platformio`, Python ≥ 3.10). The `esp32s3`
environment is pinned to `espressif32@6.7.0`, which bundles
`framework-espidf ~3.50201.0` = **ESP-IDF v5.2.1** exactly.

```bash
# Build firmware + generate the embedded web UI (tools/gen_webpage.py)
pio run

# Flash over USB (default: 921600 baud)
pio run -t upload

# Serial monitor (115200 baud, with exception decoder)
pio device monitor

# Host unit tests (no hardware needed)
pio test -e native
```

Firmware artifacts land in `.pio/build/esp32s3/` (`firmware.bin`,
`bootloader.bin`, `partitions.bin`).

> **First build note:** PlatformIO downloads the ESP-IDF toolchain and creates a
> Python virtualenv (`~/.platformio/penv/.espidf-5.2.1`) — this takes a few
> minutes and needs a Python with `venv` support.

### Debugging over the built-in USB-JTAG

The `esp32s3` environment is preconfigured for the chip's built-in
USB-Serial/JTAG (`debug_tool = esp-builtin`):

```bash
pio run -t upload     # flash first — USB-JTAG needs the app to be running
pio debug -e esp32s3  # gdb session, breaks at app_main
```

Hardware requirements for USB-JTAG to work:

- **GPIO3 strapping (`JTAG_SEL`) must be HIGH at reset** to route the JTAG to
  the USB-Serial/JTAG controller. If it is low the JTAG is routed to the GPIO
  pads (GPIO39-42) instead and OpenOCD fails with
  `JTAG scan chain interrogation failed: all zeroes` even though the USB
  device enumerates normally. The official ESP32-S3-DevKitC-1 has a pull-up
  on GPIO3; **many clones do not** — put a 10 kΩ pull-up to 3V3 (or strap the
  pin high) on custom/production boards.
- Use the **native USB port** (USB-Serial/JTAG, GPIO19/20), not a UART bridge.
- The `DIS_USB_JTAG` eFuse must be 0 (factory default).
- The OpenOCD bundled with `espressif32@6.7.0` (v0.11.0) fails target
  examination on the S3; the environment pins `tool-openocd-esp32 @ ~2.1200.0`
  (v0.12.0), which fixes it.
- Power: with the relay energised on USB-only power, brownout resets are
  possible while probing the target — keep the supply stable (see §18).

### Partition table (`partitions.csv`)

```
nvs,      data, nvs,     0x9000,  0x10000,
otadata,  data, ota,     0x19000, 0x2000,
phy_init, data, phy,     0x1b000, 0x1000,
app0,     app,  ota_0,   0x20000, 0x400000,   (4 MB)
app1,     app,  ota_1,   0x420000, 0x400000,  (4 MB)
```

Two OTA slots with **rollback**: after an OTA the new app must run long enough
to mark itself valid, otherwise the bootloader reverts to the previous slot.

---

## 3. First boot & provisioning

1. Power the plug. The LED starts **slow blinking** (provisioning / no STA).
2. The SoftAP appears with SSID **`NetworkRecovery-XXXX`** where `XXXX` is
   derived **stably from the MAC** (last 4 hex chars) so multiple plugs never
   collide. IP: **`192.168.4.1`**.
3. The default AP/HTTPS password is derived the same way: **`NR` + last 4
   MAC bytes in hex** (e.g. `NR3a9f02c1`). While the derived password is still
   active (no custom SoftAP password configured) it is printed in the serial
   log at every boot, so the device can always be provisioned again; once you
   set a custom password, it is never logged or returned by the API.
4. Connect to the SoftAP, open `https://192.168.4.1`.
   The first connection shows the browser warning for the per-device
   self-signed certificate; accept it or install the certificate in your local
   trust store.
5. HTTPS Basic auth: user `admin`, password = the derived `NRxxxx` value
   used for initial provisioning. **No default password is compiled into the
   firmware, and passwords are never returned by the API.**
6. Go to **Config** → set your LAN SSID/password (optional), SoftAP SSID /
   password, device name, boot policy → **SAVE**.
7. Go to **Watchdog** → enable it, pick your probes → **SAVE**.

The device is fully usable from the SoftAP even with no LAN and no Internet.

---

## 4. Web UI

Mobile-first single page (embedded in flash, no external assets) with four tabs
— screenshots above ([full size](doc/screenshots/status.png) ·
[config](doc/screenshots/config.png) ·
[watchdog](doc/screenshots/watchdog.png) ·
[events](doc/screenshots/events.png)):

- **Status** — relay ON/OFF, `ON` / `OFF` / `REBOOT` buttons, watchdog state,
  STA/SoftAP status, uptime, last reboot, reset reason.
- **Config** — device name, boot policy, SoftAP, STA, HTTP auth.
- **Watchdog** — enable, mode (ALL/ANY), timers, thresholds, rate limit,
  probe editor (ping / tcp / http / dns), reset counters.
- **Events** — the persistent event log (ring buffer) with clear button.

The UI polls `/api/status` every 2 s; while a reboot cycle runs it shows a
live countdown (`RECOVERY IN PROGRESS → Power OFF → 8 s remaining`).

---

## 5. HTTPS API

Base URL: `https://192.168.4.1` (SoftAP) or the device's LAN IP. HTTP port 80 is
not enabled. Every device generates and persists its own ECC P-256
self-signed certificate and private key in NVS; the certificate is not shared
between devices.

| Endpoint                | Auth | Description                          |
|-------------------------|------|--------------------------------------|
| `GET  /`                | no   | Web UI                               |
| `GET  /api/status`      | no   | Relay, wifi, watchdog, uptime        |
| `GET  /api/config`      | yes  | Configuration without secret values |
| `POST /api/config`      | yes  | Partial overlay; missing keys kept   |
| `POST /api/relay/on`    | yes  | Power target on                      |
| `POST /api/relay/off`   | yes  | Power target off                     |
| `POST /api/relay/toggle`| yes  | Toggle relay                         |
| `POST /api/relay/reboot`| yes  | Power-cycle target (non-blocking)    |
| `GET  /api/watchdog`    | no   | Watchdog state + counters            |
| `POST /api/watchdog`    | yes  | Partial overlay of watchdog config   |
| `POST /api/watchdog/reset` | yes | Reset failure/success counters     |
| `GET  /api/events`      | no   | Persistent event log                 |
| `POST /api/events/clear`| yes  | Clear event log                      |
| `POST /api/reboot-device`| yes | Restart the ESP32 itself             |
| `POST /api/factory-reset`| yes | Wipe NVS, defaults, reboot           |
| `POST /api/ota`         | yes  | Firmware upload (raw .bin body)      |

Error codes: `200 OK`, `400 Bad Request`, `401 Unauthorized`, `404 Not Found`,
`409 Conflict` (relay busy / OTA during maintenance), `413 Payload Too Large`,
`500 Internal Server Error`.

### `GET /api/status` example

```json
{
  "device_name": "network-watchdog",
  "version": "1.0.0",
  "uptime": 123456,
  "reset_reason": "power_on",
  "boot_policy": "always_on",
  "config_valid": true,
  "relay": "on",
  "relay_state": "on",
  "relay_busy": false,
  "reboot": { "active": false, "phase": "idle", "remaining_ms": 0,
              "total_ms": 10000 },
  "wifi": { "sta_connected": true, "sta_ip": "192.168.1.42",
            "ap_active": true, "ap_ip": "192.168.4.1", "rssi": -52 },
  "mqtt": { "enabled": true, "connected": true, "host": "broker.emqx.io",
            "port": 1883, "event_topic": "plug/event", "tls": false },
  "watchdog": { "enabled": true, "state": "healthy", "mode": "all",
                "failures": 0, "successes": 3, "reboots": 2, "max_reboots": 3,
                "locked": false, "lockout_ends_ms": 0, "paused": false,
                "grace_remaining_ms": 0, "probe_count": 3 },
  "ota": { "slot": "app0", "state": "valid" },
  "last_reboot": { "kind": "watchdog", "previous_uptime": 123, "wall_time": 0,
                   "boot_id": 987654321, "same_boot": false },
  "last_reset": { "reason": "ota", "uptime": 5678, "wall_time": 1725100000,
                  "boot_id": 987654321, "known": true }
}
```

`uptime`, `previous_uptime` and `last_reset.uptime` are in **seconds**;
`remaining_ms`, `total_ms`, `lockout_ends_ms` and `grace_remaining_ms` are in
**milliseconds**. `lockout_ends_ms` is an absolute monotonic timestamp (0 while
not locked); `same_boot` is true when the recorded power cycle happened during
the current ESP32 run. The `ota` object reports which slot is running and its
rollback state (`new`, `pending_verify`, `valid`, ...).

`last_reboot` tracks the last **relay power-cycle** of the controlled device
(manual or watchdog). `last_reset` tracks the last **ESP32 reboot** of the plug
itself, with `reason` one of `power_on`, `external`, `software`, `panic`,
`interrupt_wdt`, `task_wdt`, `other_wdt`, `deep_sleep`, `brownout`, `sdio`,
`usb`, `ota`, `factory`, `unknown`. Graceful resets (OTA, reboot API, factory)
are recorded just before `esp_restart()` with an exact uptime and timestamp;
crash/brownout resets are only observable at the next boot, so `uptime`/`boot_id`
are 0 then. `wall_time` is a real epoch timestamp only when NTP is synced
(STA + internet); otherwise it is 0.

### Configuration schema (partial overlay)

```json
{
  "device_name": "router-watchdog",
  "boot_policy": "always_on",
  "wifi": { "enabled": true, "ssid": "..." },
  "ap":   { "ssid": "NetworkRecovery-1a2b", "channel": 1, "max_clients": 4 },
  "http_auth": { "user": "admin" },
  "mqtt": { "enabled": true, "host": "broker.emqx.io", "port": 1883,
             "username": "", "password": "", "topic": "plug", "tls": false },
  "watchdog": {
    "enabled": true,
    "mode": "all",
    "interval_ms": 10000, "timeout_ms": 2000,
    "failure_threshold": 6, "success_threshold": 3, "confirm_failures": 2,
    "boot_grace_ms": 120000, "power_off_ms": 10000,
    "max_reboots": 3, "window_ms": 3600000,
    "probes": [ { "type": "ping", "target": "192.168.1.1" } ]
  }
}
```

Any key that is absent keeps its current value. Passwords are never returned
by `GET /api/config`; omit a password from POST to keep it unchanged. All
ranges and JSON types are validated server-side (`400` +
`{"error": "..."}` on violation). Configuration writes are transactional and
persisted in alternating NVS records. `config_version` is persisted for future
migrations.

### MQTT event telemetry

When `mqtt.enabled` and the plug is on a **STA with internet** (brokers are
external to the SoftAP), every event is published as JSON to
`<topic>/event`:

```json
{"type":"relay_on","msg":"manual on","uptime_ms":123456,"wall_time":1725100000}
```

- QoS 1, non-retained; `wall_time` is the NTP epoch (0 while unsynced). The
  message field is JSON-escaped, so free-text event messages can never break
  the payload.
- While offline (SoftAP-only or no STA), events are buffered in RAM
  (oldest-first, capacity 24) and flushed automatically on reconnect (and
  opportunistically once per second while connected). The buffer is
  best-effort RAM only: it does not survive power loss, and changing the
  broker/topic in the config discards events queued for the old broker.
- Saving the MQTT configuration restarts the client so the new broker/topic
  takes effect immediately.
- Before an OTA reboot the device persists the event log and waits up to 3 s
  for the broker to acknowledge the final `ota_end` publish, so a successful
  upload is visible in the log and over MQTT even though the device restarts
  right after.
- TLS: set `tls: true` and `port: 8883`; else plain TCP 1883.
- A public anonymous broker like `broker.emqx.io` on port 1883 works for
  quick testing without a password.

---

## 6. Network watchdog

The watchdog is the core feature. It is **independent of manual control** and
**disabled by default** until you configure it.

### Probe types

| Type | Checks                                   |
|------|------------------------------------------|
| ping | ICMP echo to a host (lwIP `ping_sock`)   |
| tcp  | TCP connect to `host:port`               |
| http | TCP connect + HTTP GET `host:port/url`   |
| dns  | Resolve a hostname                       |

### State machine with hysteresis (no false positives)

```
HEALTHY ── failures >= failure_threshold ──▶ SUSPECT
SUSPECT ── confirm_failures more failures ──▶ CYCLE (relay OFF → ON)
CYCLE ── relay ON ──▶ GRACE (boot_grace, no probing) ──▶ RECOVERING
RECOVERING ── success_threshold successes ──▶ HEALTHY
RECOVERING ── failures again ──▶ next CYCLE (rate-limited)
Rate limit exhausted ──▶ LOCKOUT
```

A **single timeout never reboots anything**. Defaults: interval 10 s,
timeout 2 s, failure threshold 6, confirm 2, success threshold 3, boot grace
120 s, power off 10 s.

### Trigger mode

- `mode = all` (**default, recommended**): all probes must fail to trigger.
- `mode = any`: any probe failing triggers.

Use `all` so an Internet outage alone (with a working router) does not reboot
your router. Example setup: `ping 192.168.1.1` (router) + `ping 8.8.8.8`
(Internet) + `dns one.one.one.one`.

### Rate limiting (no infinite reboot loops)

Max **3 power cycles per 1 hour** (configurable). When exhausted the watchdog
enters `LOCKOUT`:

- the device keeps working normally (relay stays ON, AP/UI available);
- the lockout is shown in the UI and `/api/status`;
- it can be **cleared manually** (`POST /api/watchdog/reset`) or expires when
  the window slides.

### Manual override

A manual relay command (button or API) **pauses the watchdog**: failures are
ignored during a manual reboot and for the boot-grace window, then the
watchdog resumes with fresh counters. Manual control always has priority.

### Invariants

1. A reboot can never leave the target permanently OFF due to an ESP32 crash
   (boot policy + bootloader rollback).
2. No infinite reboots (rate limiter).
3. SoftAP stays up while STA is down.
4. Manual commands are never lost to a watchdog state change (command queue).
5. Power cycles have deterministic timing (monotonic `esp_timer`, never
   wall-clock).
6. No network operation can block the relay state machine (all probes run on a
   dedicated task with timeouts, results are queued).
7. Corrupt config → safe defaults + provisioning SoftAP.
8. The device is always recoverable without Internet (SoftAP).
9. Watchdog timers are monotonic.
10. The relay state is explicit from the first line of the boot sequence.

---

## 7. Boot sequence & relay policy

Deterministic boot:

1. logging → 2. NVS/config/TLS credentials → 3. GPIO → 4. relay driver →
5. LED → 6. button → 7. SoftAP → 8. HTTPS server → 9. STA connect (if
configured) → 10. watchdog engine → 11. apply **boot relay policy** → 12. run.

Boot policy (configurable): `always_on` (**default** — target powered after any
boot/power loss), `always_off`, `restore_last` (persisted relay state).
Relay state is persisted only on significant transitions, never continuously.

Reset reason (`power_on`, `brownout`, `software`, `panic`, `task_wdt`, ...) is
logged and exposed in `/api/status`.

---

## 8. Button gestures

Software-debounced state machine (no `delay()`); gestures fire on **release**
— a stuck button never fires, release bounce never double-fires.

| Gesture          | Action                        |
|------------------|-------------------------------|
| Short press      | Toggle relay                  |
| Long press (3 s) | Reboot target                 |
| Very long (10 s) | Factory reset / provisioning  |

Presses between ~1 s and 3 s are deliberately ignored (protects against
accidental commands). During an ongoing reboot the machine is `busy` and
rejects new commands deterministically.

---

## 9. LED states

| Pattern       | Meaning                                   |
|---------------|-------------------------------------------|
| Solid ON      | Relay ON, all normal                      |
| Solid OFF     | Relay OFF, all normal                     |
| Slow blink    | STA disconnected / provisioning           |
| Fast blink    | Watchdog recovery in progress             |
| Double blink  | Watchdog lockout                          |
| Triple blink  | Configuration error                       |

The LED pattern is a pure function of time — it never blocks the firmware.

---

## 10. OTA

- Upload from the web UI (**Config → Firmware → upload .bin**) or
  `POST /api/ota` with the raw firmware body.
- Requires HTTPS and HTTP Basic auth.
- Streams into the **other** OTA slot; image is verified by `esp_ota_end`
  before the boot partition is switched; NVS configuration is untouched.
- Rejected with `409` while the relay is mid power-cycle (maintenance mode).
- Lifecycle events (`ota_start`, `ota_end` on success, `ota_failed` with the
  reason on abort/invalid image) go to the event log and MQTT. On success the
  log is persisted and the `ota_end` publish is acknowledged before reboot;
  on failure the device keeps running and the failure stays visible.
- After boot the app marks itself valid (rollback protection): a new
  firmware is only considered good once it boots and marks itself valid; if
  it crashes at any point before that (we never assume it ran), the bootloader
  reverts to the previous image. When that happens, the surviving firmware
  detects the rollback on its next boot (it is the VALID image, the previous
  reset was a crash, and the other slot was rejected by the bootloader) and
  logs `ota_failed` / "rollback to previous firmware" to the event log and
  MQTT -- so a rollback is visible over the air as well as in the UI, no
  matter when or how the new image crashed.

Build the OTA image with a plain `pio run`; the flashable artifact is
`.pio/build/esp32s3/firmware.bin`. There is no filesystem image: the web UI is
embedded into the firmware itself by the pre-build step (`tools/gen_webpage.py`).

**Rollback details:** after boot the app marks the running image valid only
once it is **both** past 60 s of uptime **and** serving HTTPS (the web stack is
part of the critical path, so a firmware that boots but cannot serve the UI is
still rolled back). Until then the image stays `PENDING_VERIFY` and any crash
hands control back to the bootloader.

---

## 11. Factory reset

`POST /api/factory-reset` (or 10 s button hold):

1. wipes NVS configuration and the event log;
2. restores safe defaults (`always_on` boot policy, watchdog disabled);
3. leaves the relay ON (safe, predictable state);
4. reboots into provisioning (SoftAP + default derived credentials); TLS credentials are regenerated.

Firmware itself is **not** erased.

---

## 12. Security model

- No cloud, no ports opened to the Internet.
- Admin only from the LAN (when STA is configured) or the local SoftAP.
- HTTPS-only on port 443; port 80 is not enabled and no credentials are sent
  over cleartext HTTP.
- Every device generates a unique ECC P-256 private key and self-signed
  certificate on first boot, persists them in NVS, and reuses them after
  reboot/OTA. The first browser connection requires accepting the self-signed
  certificate or installing it in a local trust store.
- SoftAP secured with **WPA2** (empty configured password → derived from the
  device identity). The derived initial value is printed once for provisioning;
  custom values are never returned by the API or logged.
- HTTPS Basic auth on every sensitive endpoint (relay, config, OTA, factory
  reset, reboot), compared in constant time so the handshake timing does not
  leak the credentials. `GET /api/status`, `GET /api/watchdog` and
  `GET /api/events` are public for the UI. Configuration GET responses never
  contain passwords.
- Bounded request bodies (4 KB JSON, 8 MB OTA), bounded buffers throughout,
  no unbounded string operations, passwords never logged.

---

## 13. Project layout

```
LICENSE                   MIT, © 2026 Domenico Ventura
include/config.h          Board pins + constants
lib/logic/               Pure-C state machines & model (host-testable):
                         config_model, watchdog_engine, relay_machine,
                         rate_limiter, button_machine, led_machine,
                         event_log, config_json (cJSON), mqtt_payload,
                         ota_rollback
lib/cjson/               Vendored cJSON (MIT)
src/main.c               app_main() entry
src/app/app_control.*    Orchestrator: command queue → relay machine → driver;
                         all HTTP handlers, factory reset, reset/reboot records
src/hardware/            relay_driver, led, button (GPIO)
src/network/             wifi_mgr, probe_runner, http_server
                         (esp_https_server), mqtt_client (esp-mqtt)
src/security/            per-device TLS key/certificate generation and storage
src/storage/             config_store, event_store (NVS, atomic records)
src/system/              logger, time_mgr (SNTP), mono_time, esp_identity
src/web/index.html       Web UI → webpage.h (generated by tools/gen_webpage.py)
test/                    Host unit tests (Unity), one group per module
tools/gen_webpage.py     Pre-build step: index.html → C header
```

### Concurrency

One control task owns the relay state machine, watchdog engine, LED and button
machines. HTTP handlers enqueue relay commands into a FreeRTOS queue instead of
acting on the GPIO; configuration writes apply a server-side-validated overlay
to the shared config under a mutex (relay timings, Wi-Fi and MQTT are
reconfigured from the same critical section); **no task writes the relay GPIO
directly except through the relay machine**. A mutex guards shared
config/state, and a dedicated one guards the event ring against the control
task, the HTTP handlers and the OTA upload path. The hardware watchdog and
task watchdogs stay enabled.

### Persistence

- NVS stores alternating validated configuration records, per-device TLS
  credentials, relay state, reboot metadata and a debounced event-log snapshot.
- Event log is a 48-slot RAM ring buffer; the 24 most recent are persisted.
- Relay state writes are deduplicated and retried after storage errors.

---

## 14. Design notes

Rationale behind a few implementation choices, for anyone reviewing the
codebase or designing something similar.

### Logging: a 46-line custom logger instead of `esp_log`

The application does not use the ESP-IDF `ESP_LOGx` macros.
`src/system/logger.c` implements a minimal logging layer that reproduces the
ESP-IDF console format (`I (7961) tag: message`):

- **Config-independent output** — no ANSI colors, no behavior depending on
  `CONFIG_LOG_*` switches: captured logs are plain, parseable text and stay
  stable across IDF versions.
- **Blends with component logs** — the IDF components (Wi-Fi driver, mbedTLS,
  NVS) keep logging through `esp_log`, so application and component lines are
  visually identical in the monitor and the exception decoder keeps working.
- **Explicit thread safety** — one mutex makes each line atomic on stdout; two
  tasks can never interleave a partial line.
- **Bounded and allocation-free** — a 192-byte stack line buffer, clamped
  `vsnprintf`; the path never touches the heap.
- **Still compile-time checked** — the `LOG_E/W/I/D` macros carry
  `__attribute__((format(printf, ...)))`, so `-Wall -Wextra` catches
  format-string bugs exactly as `esp_log` would.

All call sites go through `logger.h`, so switching to `esp_log` (or to deferred
logging) is a one-file change: the decision is deliberately reversible.

### Pure-C logic layer (`lib/logic/`)

Every decision-making module (watchdog engine, relay machine, rate limiter,
button/LED machines, event log, config model/JSON, MQTT payload, OTA rollback
detection) compiles **without any ESP-IDF header**:

- time is injected as an explicit monotonic `now_ms` argument — the logic
  never reads a clock itself;
- hardware sits behind an interface (the `relay_driver_if_t` function-pointer
  vtable), so tests plug in a fake driver;
- the device layer is a thin adapter (e.g. `ota_state_to_model()` maps
  `esp_ota_img_states_t` to the model enum).

This is what makes the host test suite possible: the same sources run on the
PC with a scripted fake clock, which is how the fault-injection test drives
the full watchdog loop (probe results → cycle → grace → recovery → lockout)
deterministically.

### Queue-based concurrency

One control task owns all the state machines (relay, watchdog, LED, button).
Everything else communicates with it through FreeRTOS queues:

- **HTTP handlers** enqueue relay commands (`cmd_queue`) and return
  immediately — the response only reflects enqueue/busy status, and the
  control task is the single writer of relay/engine state.
- **The probe task** runs all network operations with per-probe timeouts and
  pushes one boolean per cycle into `probe_queue`; a hanging probe can never
  block the relay state machine.
- **Locks are layered**: `app->lock` (non-recursive) guards config/engine/relay
  access; a dedicated lock guards the event ring against the control task, the
  HTTP handlers and the OTA upload path; Wi-Fi and MQTT each own a lock with a
  documented no-lock-order-inversion rule (never hold the module lock while
  calling into the middleware).

The non-recursive-mutex discipline is deliberate: `factory_reset_apply()`
documents "caller must hold the lock" instead of re-taking it, which keeps the
lock scope visible at every call site.

## 15. Tests

`pio test -e native` runs 77 host tests (no hardware, no network):

- watchdog: hysteresis (1/5/6 failures), single timeout never reboots, success
  resets counters, recovery flow, grace window, rate limit (3 reboots allowed,
  4th locks out), window expiry, manual clear, pause/resume, disabled;
- relay machine: manual set/toggle, reboot timing, busy rejection, no-op on
  same state, custom durations;
- rate limiter: budget, window slide, lockout expiry, reset;
- button: short/long/very-long, mid-length ignored, noise, stuck button,
  release bounce, back-to-back presses;
- LED patterns; event log ring/eviction (incl. the `ota_failed` type);
  config defaults/validation; JSON round-trip, partial overlays, invalid
  values rejected;
- MQTT payload (`mqtt_payload`): the event JSON is always valid, the message
  field survives quotes/backslashes/control characters, truncation is safe;
- OTA rollback (`ota_rollback`): exhaustive truth table of the inverted logic
  (VALID + crash reset + other slot rejected → rollback; fresh PENDING_VERIFY
  images and graceful resets are never reported);
- **fault injection**: the full loop (probe results → engine → relay cycle →
  grace → recovery → lockout) scripted with a fake clock and fake relay driver.

---

## 16. Quick start: watchdog on your router

1. Flash and power the plug; connect phone to `NetworkRecovery-XXXX`.
2. Open `https://192.168.4.1`, accept/install the per-device self-signed certificate,
   and enter the derived HTTPS password.
3. **Config**: set a SoftAP password (≥ 8 chars) and, optionally, your LAN
   credentials. Save.
4. **Watchdog**: enable, mode `all`, and add probes, e.g.:
   - `ping 192.168.1.1` (your router — change to its IP)
   - `ping 8.8.8.8` (Internet)
   - `dns one.one.one.one`
   Keep defaults for thresholds. Save.
5. Attach the target device to the relay output. Done.

**To test recovery:** with the watchdog enabled, unplug the target's WAN or
hold its reset until the network is truly down. Within a few probe cycles the
plug will power-cycle the target; the LED blinks fast during recovery and the
UI shows `RECOVERY IN PROGRESS`.

---

## 17. Secure Boot and Flash Encryption provisioning

The normal PlatformIO build does **not** enable Secure Boot or Flash Encryption
and never burns eFuses. These features are irreversible production operations,
not application configuration switches. For production provisioning, use a
separate staging environment and keep signing/encryption keys outside the
repository:

1. validate HTTPS, OTA rollback and recovery on unfused hardware;
2. generate and protect the Secure Boot signing key and Flash Encryption key;
3. flash the bootloader, partition table and signed firmware using the official
   ESP-IDF provisioning flow;
4. burn eFuses only after a documented staging test and preserve the required
   key backups securely;
5. verify signed OTA and recovery on a provisioned device before deployment.

Secure Boot prevents unauthorized firmware; Flash Encryption protects the
per-device TLS private key at rest. Neither feature removes the need for the
per-device certificate design or protects the TLS key while it is in RAM.

## 18. Known limits / hardware notes

- Pins and timings assume the board described above; change
  `include/config.h` if your board differs.
- The SoftAP + STA share one radio: with STA active the AP throughput is
  limited, which is fine for a control channel.
- PSRAM mode is set for the **N16R8 module, which ships 8 MB OCTAL PSRAM**: the
  default in `sdkconfig.defaults` is `CONFIG_SPIRAM_MODE_OCT=y`. If you ever
  swap to a 2/4 MB quad-PSRAM module (e.g. N16R2) use
  `CONFIG_SPIRAM_MODE_QUAD=y` instead — a wrong mode makes the boot abort with
  `PSRAM ID read error` / `Failed to init external RAM`.
- Brownout: the ESP32 resets if the supply dips (observed on USB-only power
  with the relay energised). For production, use an adequate 5 V supply and
  bulk capacitance (≥ 100 µF on the 3V3 rail) — this also keeps the debug
  session stable.
- OTA via the web UI works with any browser; large uploads take a while over
  the SoftAP (small Wi-Fi packets).

---

## 19. Personal project notice

This is a **personal project**, developed independently, on personal time and
equipment. It is not affiliated with, endorsed by, or derived from any
employer, client or other organization; no proprietary or confidential material
was used.

Built exclusively on free and public software: **ESP-IDF** (Apache-2.0),
**PlatformIO** (Apache-2.0), the vendored **cJSON** (MIT, see `lib/cjson/LICENSE`),
and lwIP (BSD) as part of the IDF toolchain.
