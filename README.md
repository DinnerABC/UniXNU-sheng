# UniXNU sheng

[中文](README.zh-CN.md)

Part of [UniXNU](https://github.com/UniXNU/UniXNU). Xiaomi Pad 6S Pro 12.4 (`sheng`, SM8550), based on [UniXNU-sm8550-common](https://github.com/UniXNU/UniXNU-sm8550-common).

## DinnerABC personal tuning · chg5

This is the configuration used on my dual-boot **Xiaomi Pad 6S Pro 12.4** (sheng, SM8550) running **macOS 27.3 (26C5035r)**. It builds on [upstream 82b9ecf](https://github.com/UniXNU/UniXNU-sheng/tree/82b9ecf61bb4509fd69581cc8e160cc4a2e81272) and retains the two scheduler clusters, NativeMetal and DPU implementation. Later upstream changes to display standby, backlight wake and companion revisions are outside this snapshot.

| Area | Personal configuration |
| --- | --- |
| Launch, window switching and scrolling | Three efficiency cores and five performance cores. An app bundle executable starting within two seconds of input gets a 600 ms launch hint. Window switching uses the ordinary input hint. Repeated input alongside frame submissions opens a 260 ms scrolling window. Foreground main threads and eligible Renderer threads can prefer an idle X3 while GPU submission threads retain priority. [Scheduler patch](patches/xnu-12377/sheng-edge-front-main.patch) |
| Video and charging | Foreground Douyin uses the ordinary screen-on thermal table. The battery driver handles the HyperOS 4 ADSP property shift for gauges and authentication. With valid readings and sufficient thermal headroom, charge tier 15 contributes at most level 2 to system pressure in the normal screen-on profile. CPU, GPU, battery and other heat sources can independently raise pressure. [Thermal policy](package/ThermalLevel.h) |
| Speakers and microphones | Upstream Dolby DAP and CS35L43 support with local stock calibration. The [16-step speaker curve](hal/ShengAudioVolume.h) starts at −51 dB, reaches −31 dB at half volume and 0 dB at maximum. Zero mutes. Defaults use 10 ms periods, four buffers in flight and 300/40 ms playback/capture safety offsets. CoreAudio timing refreshes when the service connects late. Full Dolby Atmos rendering remains unverified. |
| Brightness | The [BLC2](package/AppleARMBacklight.cpp) KTZ8866 curve targets 15, 140 and 500 nits. Slider zero stays visible at DBV 892. Lid and display power events can still blank the panel. These targets have no independent photometer measurements. |
| Stylus | `touch-pen=4` combines Novatek coordinates, BLE discovery, HID pressure and buttons. M80p and P81c report profiles are present. End-to-end writing still needs verification per model. |
| Fingerprint | Experimental | FPC1020 driver and managed runtime with local TAs. See verification notes above. |
| Storage and sessions | Dedicated `unixnu` root partition, v0 boot header and separate payload. The companion Core reuses matching read-only IPSW mounts and honors the login window's reopen choice. |

### CPU limits while charging

The [charge policy](package/ShengChargeThermal.h) supplies a fallback ceiling. The [governor](package/CpuFreqProbe.cpp) adjusts the additional limit on the performance cores and X3 according to thermal headroom. Percentages refer to each domain's non-turbo maximum and do not predict performance gains.

| Charge tier | 3–6 | 7–8 | 9–11 | 12–13 | 14–15 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Qualified steady ceiling | 95% | 90% | 85% | 80% | 75% |
| Short interaction ceiling | 100% | 95% | 90% | 85% | 80% |

Bursts end with the input hint and are limited to the first 600 ms of each 1200 ms window. Passive frames cannot start one. Low power mode, excessive heat or invalid readings prevent relaxation. At tiers 0–2, at full charge or outside charging, this additional ceiling is inactive. JEITA, USB protection, firmware current limits and critical thermal safeguards remain in place. Compare `scene` and `charge_cap_pct` in `kern.unixnu_cpufreq` with `kern.unixnu_charger_diag`.

### Companion sources and verification

- Pair with [Core](https://github.com/DinnerABC/UniXNU/tree/347d7bce492512ad2be324667b30359d26f2514c). Use the pinned ShengUfs, QcaBluetooth and ShengHidInput submodules as local modules. ShengNovatekTouch is pinned to the revision from [upstream PR 9](https://github.com/UniXNU/ShengNovatekTouch/pull/9). Firmware uses [uefi-sheng f8cd5789](https://github.com/UniXNU/uefi-sheng/tree/f8cd5789f33614fabee0901fbb512b050efbaa58).
- Set `SHENG_BLC2=1`, provide a local `SHENG_STOCK_AUDIO_MANIFEST` and point `SHENG_FINGERPRINT_SOURCE` at the [fingerprint client](https://github.com/DinnerABC/xiaomi-fingerprint-macos/tree/6f678239ff95aeea02a1a62b18c8a04a37b20069). Supply calibration, TAs, keys, Data seed and images locally. Preserve the installed partition, volume identity and policies when updating.
- chg5 built and reached the desktop. Battery reporting waited for ADSP channel readiness on first boot and recovered after a reboot of the same image. The cause is open. Testing paused at full charge, so performance and power changes relative to chg4 remain unverified.
- The current BLE tests and seven kernel pen models pass. Two legacy checks still expect the previous layout. `check-pen-port-host.py` requires the retired `PenMotion.h` filter, and `check-sheng-pen-host.py` expects a board without a pen boot argument.

Target: **macOS 27.3 (`26C5035r`)** (16K CPU / 4K GPU hybrid, `NativeMetal`).
iPadOS (`27` / `26` / `17`) is unmaintained and untested recently.

## Status (macOS 27.3)

| Feature | Status | Details |
| --- | --- | --- |
| CPU | ✅ Working | SM8550 8-core, 16K/4K hybrid, Edge, DVFS, DDR BCM, thermal |
| GPU | ✅ Working | Adreno 740 (`NativeMetal`), DCVS, LLCC |
| Internal Display | ✅ Working | 120 Hz dual-DSI, DPU 9.0 UBWC 4.0 scanout, HW VSync, backlight |
| External Display | ✅ Working | USB-C DP Alt-Mode, DPU 9.0 UBWC 4.0, HW VSync, hotplug |
| Video Decode | ✅ Working | `QcomIris` + VideoToolbox HW decode (H.264 / HEVC / VP9 / AV1) |
| Storage | ✅ Working | Native UFS root, persistent APFS Data |
| Touch | ✅ Working | Novatek SPI touch, palm rejection, wake recovery |
| Keyboard & Input | ✅ Working | Pogo cover, trackpad, backlight, lid Hall, USB/BT keyboards & mice |
| USB-C & OTG | ✅ Working | DWC3 Device + xHCI Host/OTG (drives, docks, hubs), UCSI, PS5169 |
| Wi-Fi & Net | ✅ Working | WCN7850 2.4/5 GHz, AWDL, USB Ethernet |
| AirDrop | ✅ Working | Everyone only |
| Bluetooth | ✅ Working | WCN7850 HCI, audio & HID |
| Audio & Mic | ✅ Working | 8-speaker Dolby/CS35L43 HAL, 4-mic SoundWire |
| Battery & Charge | ⚠️ See notes | Dual gauge, PD/MiPPS, bypass and personal thermal policy. ADSP startup issue observed. |
| Sleep & Wake | ✅ Working | Display standby, lid/power-button sleep & wake, core PSCI wait |
| Ambient Light | ✅ Working | QMI/SNS ALS auto-brightness |
| Fingerprint | Experimental | FPC1020 driver and managed runtime with local TAs. See verification notes above. |
| Buttons & LED | ✅ Working | Power/volume keys, status LED |
| Camera | ✅ Working | Virtual UVC 1.1 (`QcomCamera` via `cam=1`) |
| Apple Services | ✅ Working | Apple ID / iCloud, Mac App Store, AirPlay, Apple Music |

## Historical upstream v1.0.0 installation guide

> The following CI and first-install instructions apply to the old upstream release. Do not use them to upgrade an installed chg5 system.

### 1. Fork and Pin Release

Fork [UniXNU/UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng). You **must** run CI from the **`v1.0.0`** Release tag (`main` is still a work in progress and is not ready to flash).

> **Required for `v1.0.0`**: When running CI on `v1.0.0`, you **must** set `unixnu_ref=24d4779e28a6536f18d42bdcb1ea5ce8f5a09009` (`v1.0.0` predates [configs/companion-pins.toml](configs/companion-pins.toml); future releases pin `UniXNU`, `NativeMetal`, and `uefi-sheng` automatically).

### 2. Account, Seed, and Data Size

- **Username / Password**: Default admin is `unixnu` (auto-login, OOBE skipped). Set GitHub Secret `UNIXNU_LAB_PASSWORD` (defaults to `password`; change after login). Local builds accept `--user NAME:PASSWORD` in `make-macos-data-seed.py`.
- **Seed (optional)**: Input `unique_chip_id` or Secret `UNIXNU_UNIQUE_CHIP_ID` (8 hex digits, default `00000001`). Fresh Data initialization (`aks-data-identity=2`) generates a unique AKS ID per device, while normal boots/upgrades default to `aks-data-identity=1` to preserve existing keychains and Apple ID logins; a custom seed also sets unique Wi-Fi/BT MACs.
- **Data Size (`data_size_gib`)**: Default `210` GiB (`215` GiB on iPadOS 27). Set `data_size_gib` for dual-boot or partitions under 210 GiB (used when `init_data=true`).

### 3. Optional Proprietary Files

- **Fingerprint (optional)**: Extract signed `fpcsheng.mbn` + `keymint.mbn` (matching `firmware/fingerprint/manifest.json`) from your `sheng` dump. Place in `.cache/firmware/qcom/sm8550/sheng/` (local build) or `/private/var/ngpu/firmware/qcom/sm8550/sheng/` (on device), reboot, and enroll in `Xiaomi Fingerprint.app`.
- **Apple Music FairPlay (optional)**: Works via `MusicBridge` (EME) out of the box. For native FairPlay, extract `libCoreFP.so`, `libFPDIFor3P.so`, `libCoreADI.so`, `libCoreLSKD.so`, and `libstoreapi.so` from an `arm64-v8a` Android Apple Music APK to `/private/var/db/unixnu-corefp/lib/` on the tablet and reload `org.unixnu.corefp-helper`.

### 4. Official Apple IPSW and Root Image (First Install)

1. Download Apple's `UniversalMac_27.3_26C5035r_Restore.ipsw` (URL in `UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml`).
2. Partition per the [dual-system guide](https://unixnu.com/porting/dual-system-partition) (or dedicate `userdata`).
3. Check out `UniXNU` at `24d4779e28a6536f18d42bdcb1ea5ce8f5a09009` for `v1.0.0` (or the commit pinned in `configs/companion-pins.toml` for later releases) and build `userdata-root.img`:

```sh
./unixnu build userdata -D ../UniXNU-sheng --os macos-27 --ipsw /path/to/UniversalMac_27.3_26C5035r_Restore.ipsw --dry-run
./unixnu build userdata -D ../UniXNU-sheng --os macos-27 --ipsw /path/to/UniversalMac_27.3_26C5035r_Restore.ipsw
```

### 5. Run CI

In your fork: **Actions -> `package` -> Run workflow**, pick tag **`v1.0.0`** (do not use `main`, which is still a work in progress and not ready to flash), **set `unixnu_ref=24d4779e28a6536f18d42bdcb1ea5ce8f5a09009`** (leave empty on future releases that include `configs/companion-pins.toml`), and set `os=macos`, `page_size=16k`, `ram` (`8gb`/`12gb`/`16gb`/`all`), `init_data=true`, and `data_size_gib` if needed. Download `images-macos-16k-*` (and optionally back up `installation-seed-macos-16k`).

### 6. Flash (Match RAM SKU)

```sh
# First install: flash root image
fastboot flash userdata out/sheng/macos-27.3-26C5035r/sheng_macos/userdata/userdata-root.img
fastboot reboot bootloader

# Pick boot-8gb.img / boot-12gb.img / boot-16gb.img matching your RAM SKU
fastboot boot boot-8gb.img
# Or flash active slot (boot_a / boot_b)
fastboot flash boot_a boot-8gb.img
```

## Record and License

See [porting.toml](porting.toml) for subsystem records. Licensed under [BSD-2-Clause-Patent](LICENSE).
