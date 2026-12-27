# UniXNU sheng

[English](README.md)

属于 [UniXNU](https://github.com/UniXNU/UniXNU)。小米平板 6S Pro 12.4 (`sheng`, SM8550)，基于 [UniXNU-sm8550-common](https://github.com/UniXNU/UniXNU-sm8550-common)。

## DinnerABC 自用特调 · chg5

适用于小米平板 6S Pro 12.4（`sheng`，SM8550），目标系统为 **macOS 27.3（26C5035r）**。本分支记录我在已安装双系统的平板上使用的组合。设备代码基于 [上游 82b9ecf](https://github.com/UniXNU/UniXNU-sheng/tree/82b9ecf61bb4509fd69581cc8e160cc4a2e81272)，保留上游两簇、NativeMetal 和 DPU 路径。上游后续的显示待机、背光唤醒和组件更新未并入这个快照。

| 使用场景 | 自用调整 |
| --- | --- |
| 启动应用、切换窗口、滑动 | 沿用 3 个能效核和 5 个性能核的两簇布局。输入后 2 秒内检测到应用包程序启动时，提供 600 ms 启动提示。窗口切换沿用普通输入窗口，连续输入伴随渲染时使用 260 ms 滑动窗口。前台主线程和符合条件的 Renderer 可优先使用空闲 X3，保留 GPU 提交线程优先权。[调度补丁](patches/xnu-12377/sheng-edge-front-main.patch) |
| 视频和充电 | 抖音前台播放时沿用普通亮屏温控表。兼容 HyperOS 4 的 ADSP 电量计与认证属性编号偏移。亮屏普通模式下，采样有效且保护条件满足时，充电 15 档对系统热压力的贡献最高为 2 级。CPU、GPU、电池和其他真实热源仍可独立提高压力。[温控实现](package/ThermalLevel.h) |
| 扬声器与麦克风 | 沿用上游 Dolby DAP 和 CS35L43 链路，配合本机原厂校准。自用 [16 级音量曲线](hal/ShengAudioVolume.h) 首档 −51 dB、半程 −31 dB、最大 0 dB，零音量静音。默认周期 10 ms，4 个在途缓冲，播放与采集安全偏移分别为 300 和 40 ms。音频服务晚到时刷新 CoreAudio 时序。未验证完整 Dolby Atmos 渲染。 |
| 屏幕亮度 | 启用 [BLC2](package/AppleARMBacklight.cpp) 后，KTZ8866 曲线按 15、140、500 nit 三个目标点设置。滑块为零时保持最低可见亮度（DBV 892），合盖或系统关闭显示器仍可灭屏。目标值未经独立测光。 |
| 手写笔 | `touch-pen=4` 启用内核笔路径，结合 Novatek 触控坐标、蓝牙发现和 HID 压感及按键报告。包含 M80p、P81c 报告配置，完整书写体验仍待逐型号验证。 |
| 指纹 | 实验性 | FPC1020 驱动和配套用户态服务，需自备 TA。验证范围见上文。 |
| 双系统与会话 | 已安装环境使用独立 `unixnu` 根分区、v0 启动头和分离载荷。配套 Core 复用匹配的只读 IPSW 挂载，遵循登录窗口的重新打开应用选项。 |

### 边充边用时的 CPU 上限

[充电策略](package/ShengChargeThermal.h)提供保守上限，[调频器](package/CpuFreqProbe.cpp)根据实时热状态调整大核和 X3 的请求上限。百分比相对于各频率域的非 Turbo 最高频率，不代表实测频率或性能增幅。

| 充电档位 | 3–6 | 7–8 | 9–11 | 12–13 | 14–15 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 条件满足时的常态上限 | 95% | 90% | 85% | 80% | 75% |
| 短时交互上限 | 100% | 95% | 90% | 85% | 80% |

每个 1200 ms 窗口仅前 600 ms 可短时放宽，输入提示结束即回落。单纯播放视频不会触发短时加速。低电量模式、热源过热或数据不合格时不额外放宽。0–2 档、满电和未充电时不施加这项附加上限。保留 JEITA、USB、固件限流和严重过热保护。可对照 `kern.unixnu_cpufreq` 的 `scene`、`charge_cap_pct` 和 `kern.unixnu_charger_diag` 检查实际状态。

### 配套源码与验证范围

- 使用 [配套 Core](https://github.com/DinnerABC/UniXNU/tree/347d7bce492512ad2be324667b30359d26f2514c)，按本仓库 gitlink 取 ShengUfs、QcaBluetooth 和 ShengHidInput，打包时分别作为本地模块传入。ShengNovatekTouch 采用 [上游 PR 9](https://github.com/UniXNU/ShengNovatekTouch/pull/9) 的固定提交。固件基线为 [uefi-sheng f8cd5789](https://github.com/UniXNU/uefi-sheng/tree/f8cd5789f33614fabee0901fbb512b050efbaa58)。
- 自用构建使用 `SHENG_BLC2=1` 和本机的 `SHENG_STOCK_AUDIO_MANIFEST`。将 `SHENG_FINGERPRINT_SOURCE` 指向[指纹用户态源码](https://github.com/DinnerABC/xiaomi-fingerprint-macos/tree/6f678239ff95aeea02a1a62b18c8a04a37b20069)。校准文件、TA、密钥、Data 种子和镜像均需自行准备。更新已安装系统时保留原分区、卷身份和策略。
- chg5 已构建并进入桌面。首次启动电池服务未收到 ADSP 通道就绪通知，重启同一镜像后恢复，原因待查。满电时暂停了性能复测，尚无 chg5 相对 chg4 的提速或功耗结论。
- 当前蓝牙报告测试和 7 项内核笔模型通过。旧脚本 `check-pen-port-host.py` 仍依赖已移除的 `PenMotion.h`，`check-sheng-pen-host.py` 的默认关闭检查与本分支预启用笔的配置不符。

主力目标：**macOS 27.3 (`26C5035r`)** (16K CPU / 4K GPU 混合页，`NativeMetal`)。
iPadOS (`27` / `26` / `17`) 近期未维护，仍需测试。

## 硬件与特性状态 (macOS 27.3)

| 项目 | 状态 | 关键特性 |
| --- | --- | --- |
| CPU | ✅ 可用 | SM8550 8 核，16K/4K 混合页，Edge，DVFS，DDR BCM，温控 |
| GPU | ✅ 可用 | Adreno 740 (`NativeMetal`)，DCVS，LLCC |
| 内屏显示 | ✅ 可用 | 120 Hz 双 DSI，DPU 9.0 UBWC 4.0 直出，硬件 VSync，背光 |
| 外接显示器 | ✅ 可用 | USB-C DP Alt-Mode，DPU 9.0 UBWC 4.0，硬件 VSync，热插拔 |
| 视频硬解 | ✅ 可用 | `QcomIris` + VideoToolbox 硬解 (H.264 / HEVC / VP9 / AV1) |
| 存储 | ✅ 可用 | 原生 UFS 根分区，持久化 APFS Data |
| 触控 | ✅ 可用 | Novatek SPI 触控，防误触，唤醒恢复 |
| 键盘与输入 | ✅ 可用 | 磁吸 Pogo 键盘套，触控板，背光，霍尔合盖，外接 USB/蓝牙键鼠 |
| USB-C 与 OTG | ✅ 可用 | DWC3 Device + xHCI Host/OTG (硬盘/扩展坞)，UCSI，PS5169 |
| Wi-Fi 与网络 | ✅ 可用 | WCN7850 2.4/5 GHz，AWDL，USB 有线网卡 |
| AirDrop | ✅ 可用 | 仅所有人 |
| 蓝牙 | ✅ 可用 | WCN7850 HCI，音频与 HID |
| 音频与麦克风 | ✅ 可用 | 8 扬声器 Dolby/CS35L43 HAL，4 麦 SoundWire |
| 电池与充电 | ⚠️ 见上文 | 双电量计、PD/MiPPS、旁路和自用温控。曾出现 ADSP 启动异常。 |
| 休眠与唤醒 | ✅ 可用 | 息屏待机，合盖/电源键休眠唤醒，核级 PSCI 休眠 |
| 光线传感器 | ✅ 可用 | QMI/SNS ALS 自动亮度 |
| 指纹 | 实验性 | FPC1020 驱动和配套用户态服务，需自备 TA。验证范围见上文。 |
| 按键与指示灯 | ✅ 可用 | 电源/音量键，状态 LED |
| 摄像头 | ✅ 可用 | Virtual UVC 1.1 (物理 `QcomCamera` 需 `cam=1`) |
| Apple 服务 | ✅ 可用 | Apple ID / iCloud，App Store，AirPlay，Apple Music |

## 上游 v1.0.0 历史安装教程

> 以下 CI 和首次安装步骤适用于旧版上游发布包。已安装 chg5 的设备请勿照此升级。

### 1. Fork 并选择 Release

Fork [UniXNU/UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng)。**必须**从 **`v1.0.0`** Release Tag 运行 CI（`main` 分支仍在开发中，暂不能刷入）。

> **`v1.0.0` 必填参数**：运行 `v1.0.0` 的 CI 时，**必须**手动填入 `unixnu_ref=24d4779e28a6536f18d42bdcb1ea5ce8f5a09009`（`v1.0.0` 发布早于 [configs/companion-pins.toml](configs/companion-pins.toml)；后续新 Release 将通过该文件自动固定 `UniXNU`、`NativeMetal` 与 `uefi-sheng` 提交）。

### 2. 账号、Seed 与 Data 大小

- **用户名 / 密码**：默认管理员 `unixnu` (自动登录、跳过 OOBE)。在仓库 Secret 添加 `UNIXNU_LAB_PASSWORD` (未设置则默认 `password`，首次登录后请修改)。本地构建可用 `make-macos-data-seed.py --user NAME:PASSWORD`。
- **Seed (可选)**：输入 `unique_chip_id` 或 Secret `UNIXNU_UNIQUE_CHIP_ID` (8 位十六进制，默认 `00000001`)。首次初始化 Data (`aks-data-identity=2`) 会为每台设备生成独立 AKS 身份，日常启动/升级默认 `aks-data-identity=1` 以保留现有钥匙串与 Apple ID 登录；自定义 Seed 同时分配独立 Wi-Fi/蓝牙 MAC。
- **Data 大小 (`data_size_gib`)**：默认 `210` GiB (iPadOS 27 为 `215` GiB)。双系统或分区小于 210 GiB 时按需填写 (仅 `init_data=true` 时生效)。

### 3. 可选专有文件 (指纹 / Apple Music)

- **指纹 TA (可选)**：从本机 `sheng` 固件提取校验匹配的 `fpcsheng.mbn` + `keymint.mbn` (`firmware/fingerprint/manifest.json`)，放入 `.cache/firmware/qcom/sm8550/sheng/` (本地构建) 或平板 `/private/var/ngpu/firmware/qcom/sm8550/sheng/`，重启后在 `Xiaomi Fingerprint.app` 录入。
- **Apple Music FairPlay (可选)**：默认通过 `MusicBridge` (EME) 播放。如需原生 FairPlay，从 `arm64-v8a` Android 版 Apple Music APK 提取 `libCoreFP.so`、`libFPDIFor3P.so`、`libCoreADI.so`、`libCoreLSKD.so`、`libstoreapi.so` 到平板 `/private/var/db/unixnu-corefp/lib/` 并重载 `org.unixnu.corefp-helper`。

### 4. 下载 Apple 官方固件并构建根镜像 (首次安装)

1. 下载官方 `UniversalMac_27.3_26C5035r_Restore.ipsw` (链接见 `UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml`)。
2. 按 [双系统分区指南](https://unixnu.com/porting/dual-system-partition) 分区 (或独占 `userdata`)。
3. 将 `UniXNU` 检出到 `v1.0.0` 对应的提交 `24d4779e28a6536f18d42bdcb1ea5ce8f5a09009`（后续 Release 按 `configs/companion-pins.toml` 中固定的提交检出），并生成 `userdata-root.img`：

```sh
./unixnu build userdata -D ../UniXNU-sheng --os macos-27 --ipsw /path/to/UniversalMac_27.3_26C5035r_Restore.ipsw --dry-run
./unixnu build userdata -D ../UniXNU-sheng --os macos-27 --ipsw /path/to/UniversalMac_27.3_26C5035r_Restore.ipsw
```

### 5. 运行 CI

在 Fork 中进入 **Actions -> `package` -> Run workflow**，选择 **`v1.0.0`** Tag（不要选仍在开发中、暂不能刷入的 `main`），**必填 `unixnu_ref=24d4779e28a6536f18d42bdcb1ea5ce8f5a09009`**（后续带 `configs/companion-pins.toml` 的新 Release 留空即可），设置 `os=macos`、`page_size=16k`、`ram` (`8gb`/`12gb`/`16gb`/`all`)、`init_data=true` 及 `data_size_gib` (按需)。下载 `images-macos-16k-*` (建议备份 `installation-seed-macos-16k`)。

### 6. 刷入 (按内存 SKU 匹配 Boot)

```sh
# 首次安装：刷入根镜像
fastboot flash userdata out/sheng/macos-27.3-26C5035r/sheng_macos/userdata/userdata-root.img
fastboot reboot bootloader

# 按内存选择 boot-8gb.img / boot-12gb.img / boot-16gb.img
fastboot boot boot-8gb.img
# 或刷入当前槽位 (boot_a / boot_b)
fastboot flash boot_a boot-8gb.img
```

## 开发记录与许可证

子系统记录见 [porting.toml](porting.toml)。采用 [BSD-2-Clause-Patent](LICENSE) 许可证。
