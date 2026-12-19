# Pilot Kit Box Instrument Control & Telemetry API (v1)

Exposes Box onboard instrument calibration and barometric altimeter controls to the companion App over **both BLE GATT (`0x0A`) and Wi-Fi HTTP (`/api/v1/instruments`)**, backed by the single firmware source of truth (`firmware/main/pk_inst_ctrl.h` / `pk_inst_ctrl.c`).

## Capabilities Delegated to App
1. **QNH Bidirectional Sync & Mode Control**
   - Read active QNH (`hPa`), mode (`auto` GNSS-derived vs `manual`), BMP388 raw static pressure (`Pa`), QNH-corrected altitude (`baroAltFt`), ISA 1013.25 standard pressure altitude (`pressAltFt`), and barometric VSI (`vsFpm`).
   - Set Manual QNH (`950.00..1050.00 hPa`, persists to NVS and immediately updates Box PFD, `baroAltFt`, and `own.trk`).
   - Switch back to Auto-QNH (GNSS-derived, persists mode to NVS).
2. **IMU 1s Level (3D Right-Multiply Mount Tare) & Calibration**
   - Trigger **1s Level Tare** (`pk_imu_tare_persist()`): zeros roll & pitch in the 3D right-multiply mounting frame while preserving heading and forward yaw; persists to NVS.
   - Trigger **3D Forward Mount Yaw Reset** (`pk_imu_mount_yaw_reset()`): resets auto-aligned forward yaw back to `0°` while keeping pitch/roll level trim.
   - Trigger **IMU Factory Reset** (`pk_imu_factory_reset()`, safety-guarded): wipes 3D mount + NVS + BNO085 DCD and reinitializes BNO085.
3. **Live Onboard Sensor Status**
   - Includes `gnssHaeValid` / `gnssHaeFt` (WGS-84 ellipsoid height computed from GGA `MSL + geoid_sep`), `imuReady`, `imuValid`, `imuAccuracy (0..3)`, `mountYawLocked`, `mountYawDeg`, and `mountAlignCount`.

---

## 1. BLE GATT Interface

- **Primary Service UUID**: `1090AD5B-0000-1000-8000-1090AD5B0000`
- **Characteristic UUID**: `1090AD5B-0000-1000-8000-1090AD5B000A`
- **Properties**: `READ | WRITE | WRITE_ENC | NOTIFY`
  - `READ` and `NOTIFY` work immediately on connection (1 Hz periodic notify + immediate notify upon command completion).
  - `WRITE` requires an encrypted link (`WRITE_ENC`, standard Just Works pairing; identical to `0x06`).

### 1.1 Write Command Frame (3 or 7 bytes, Little-Endian)

| Offset | Size | Type | Field | Description |
|---:|---:|---|---|---|
| 0 | 1 | `u8` | `version` | Must be `1` |
| 1 | 1 | `u8` | `cmd` | Opcode (see table below) |
| 2 | 1 | `u8` | `seq` | Client sequence `0..255` (echoed in `last_seq`) |
| 3..6 | 0 or 4 | `u32` | `arg_u32` | Little-endian argument (only for 7-byte commands) |

| Opcode | Name | Total Len | `arg_u32` | Action |
|---|---|---:|---|---|
| `0x01` | `SET_QNH_MANUAL` | 7 | `qnh_hpa_x100` (`95000..105000`, e.g. `101325` = `1013.25 hPa`) | `pk_qnh_set(arg / 100.0f)` |
| `0x02` | `SET_QNH_AUTO` | 3 | — | `pk_qnh_set_mode(PK_QNH_MODE_AUTO)` |
| `0x10` | `IMU_LEVEL_TARE` | 3 | — | `pk_imu_tare_persist()` (1s Hold Level) |
| `0x11` | `IMU_YAW_RESET` | 3 | — | `pk_imu_mount_yaw_reset()` |
| `0x12` | `IMU_FACTORY_RST` | 7 | `0x52535431` (safety magic) | `pk_imu_factory_reset()` |

### 1.2 Read / Notify Status Frame (32 bytes fixed, Little-Endian)

| Offset | Size | Type | Field | Description |
|---:|---:|---|---|---|
| 0 | 1 | `u8` | `version` | `1` |
| 1 | 1 | `u8` | `flags` | Bit0=`baro_valid`, Bit1=`qnh_manual`, Bit2=`imu_ready`, Bit3=`imu_valid`, Bit4=`mount_yaw_locked`, Bit5=`gnss_hae_valid`, Bit6=`cmd_busy` |
| 2 | 1 | `u8` | `last_cmd` | Last executed opcode (`0` if none) |
| 3 | 1 | `u8` | `last_seq` | Echoed client `seq` |
| 4 | 1 | `u8` | `last_result` | `0=OK`, `1=INVALID_ARG`, `2=NOT_READY`, `3=HW_ERROR`, `4=BUSY` |
| 5 | 1 | `u8` | `imu_accuracy` | BNO085 fusion accuracy `0..3` |
| 6 | 4 | `u32` | `qnh_hpa_x100` | Active QNH in `0.01 hPa` (e.g. `101325`) |
| 10 | 4 | `u32` | `pressure_pa` | BMP388 static pressure (Pa) |
| 14 | 4 | `i32` | `baro_alt_ft` | QNH-corrected barometric altitude (ft) |
| 18 | 4 | `i32` | `press_alt_ft` | ISA 1013.25 hPa standard pressure altitude (ft) |
| 22 | 2 | `i16` | `vs_fpm` | Barometric vertical speed (ft/min) |
| 24 | 2 | `i16` | `mount_yaw_d10` | 3D mount forward yaw (`0.1 deg`) |
| 26 | 2 | `i16` | `mount_align_cnt` | Straight-accel alignment sample count |
| 28 | 4 | `i32` | `gnss_hae_ft` | GNSS WGS-84 ellipsoid height (ft, valid when Bit5=1) |

---

## 2. Wi-Fi HTTP Interface (TCP 80, Hotspot & LAN STA)

Protected by the same per-IP allow/stop policy (`pk_gdl90_wifi_ip_allowed`) as `/api/v1/radio` and `/api/v1/recordings`.

### `GET /api/v1/instruments`
Returns `200 OK` with `application/json`:
```json
{
  "version": 1,
  "deviceId": "80f1b2d78f8e",
  "deviceName": "Pilot Kit Box-D78F8E",
  "qnhHpa": 1013.25,
  "qnhMode": "auto",
  "baroValid": true,
  "pressurePa": 101386,
  "baroAltFt": 478,
  "pressAltFt": 475,
  "vsFpm": 0,
  "gnssHaeValid": true,
  "gnssHaeFt": 512,
  "imuReady": true,
  "imuValid": true,
  "imuAccuracy": 3,
  "mountYawLocked": false,
  "mountYawDeg": 0.0,
  "mountAlignCount": 0,
  "busy": false,
  "lastCmd": 0,
  "lastSeq": 0,
  "lastResult": 0
}
```

### `POST /api/v1/instruments`
Header: `Content-Type: application/json`. Returns `200 OK` with the updated JSON status above (or `400` invalid args, `403` blocked IP, `409` busy, `503` IMU not ready).

Supported JSON request bodies (optional `"seq": 0..255`):
- Set manual QNH: `{"cmd":"set_qnh","qnhHpa":1018.5,"seq":1}`
- Enable auto QNH: `{"cmd":"set_qnh_auto","seq":2}`
- 1s Level Tare (persist): `{"cmd":"imu_level","seq":3}`
- Reset 3D mount forward yaw: `{"cmd":"imu_yaw_reset","seq":4}`
- Factory reset IMU + mount: `{"cmd":"imu_factory_reset","confirm":"RESET","seq":5}`
