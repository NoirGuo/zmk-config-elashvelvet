# Velvet46 + Pad16 · ESB 双模分体固件

基于 ZMK 的 2.4 GHz ESB 分体键盘固件。Velvet46 右手和 Pad16 各装两套镜像，用组合键在“接收器”和“独立”模式之间切换，两种模式共用一份 DYA 键位。

> **ESB 链路没有加密、认证和防重放保护。** 不要输入密码，也不要使用含密码的宏。附近使用相同地址的键盘会互相串键。

**目录**：[特性](#特性) · [先更新 Bootloader](#先更新-bootloader) · [刷固件](#刷固件) · [使用](#使用) · [其他键盘怎么用](#其他键盘怎么用) · [构建](#构建) · [文档](#文档)

## 特性

| 特性 | 说明 |
| --- | --- |
| 双模切换 | Dongle 模式：左手、右手、Pad 各自连 Nano 接收器。独立模式：右手直接连电脑并接收左手，Pad 直接连电脑 |
| 左手自动跟随 | 右手切换模式后，左手自动改连右手或 Nano，不用配对 |
| 低延迟和防丢键 | 左手每 1 ms 处理一次发送；未确认的按键最长重发 150 ms，接收端按序号补漏和去重 |
| 共用键位 | 键位、宏（前 4 个）、组合键（前 4 个）和 16 个 Tap Dance 在两种模式间同步 |
| DYA Studio | 改键、宏、组合键、Tap Dance、鼠标行为、默认层等 |
| 屏幕和灯效 | 左右手 nice!view 主题；Pad 27 种 RGB 灯效 |
| 卡死恢复 | 修复右手和 Pad 独立模式的 USB 卡死；右手独立模式卡死后约 8 秒自动重启 |

改动原因和实测情况见 [修复历史](docs/fix-history.md)。

### 支持的硬件

| 设备 | 主控 | 应用起始地址 |
| --- | --- | --- |
| Velvet46 左右手 | nice!nano，nRF52840，S140 6.1.1 | `0x26000` |
| Pad16 | Rasi 板，nRF52840，S140 7.3.0 | `0x27000` |
| Nano K 接收器 | nRF52833，无 SoftDevice | `0x1000` |

三种板子的固件和 Bootloader **不能混用**。

## 先更新 Bootloader

刷双镜像固件前，先确认 Bootloader（BL）版本。进入 BL 后，打开启动盘里的 `INFO_UF2.TXT`，看版本号、Board-ID 和 SoftDevice。

右手的双镜像会写到约 `0xE0B00`：

| nice!nano BL | UF2 可写到 | 双镜像 |
| --- | --- | --- |
| 0.6.0 | `0xAD000` | **不能用**，后半部分写不进去 |
| 0.6.1 及以上 | `0xEA000` | 空间足够 |
| **0.9.2（推荐）** | `0xEA000` | 右手的镜像选择器按此版本适配 |

更新版本没有在这套固件上测试过。左手是单镜像，不受 0.6.0 的上限影响。

### 更新 nice!nano 的 BL

1. 用 DYA 备份键位。**更新会覆盖部分应用区，也可能清掉右手独立模式的设置。**
2. 核对 `INFO_UF2.TXT`：Board-ID 是 nice!nano，SoftDevice 是 S140 6.1.1。不一致就不要刷，兼容板请用卖家提供的 BL。
3. 下载 [`update-nice_nano_bootloader-0.9.2_nosd.uf2`](https://github.com/adafruit/Adafruit_nRF52_Bootloader/releases/download/0.9.2/update-nice_nano_bootloader-0.9.2_nosd.uf2)，拖入启动盘。写完自动重启前不要断电。
4. 重新进入 BL，确认版本变成 0.9.2。
5. 重新刷入键盘固件。

### 其他两块板

- **Nano K 接收器**：普通固件更新不需要更新 BL。需要短插拔恢复，或 macOS 复制中断时，再看 [Nano BL 说明](bootloader/README.md)。它的 BL 更新会清除设置和配对，必须按 01 → 02 两步完成。
- **Pad16**：使用 Rasi BL，不要刷 nice!nano 的 BL。要求和修正版的构建方法见 [Pad 硬件说明](pad/README.md#rasi-bl-short-power-cycle-recovery)。

## 刷固件

[下载当前构建（f365659）](https://github.com/S7venYoung/zmk-elashvelvet/actions/runs/51289768258)，需要登录 GitHub。Actions 产物会过期，过期后请自行[构建](#构建)。Release 里的 v0.1.0 是旧版，不含防丢键和共用键位。

| 设备 | 产物 | 文件 |
| --- | --- | --- |
| Nano | `pad-dual-shared-nano` | `velvet_nano_dongle.uf2` |
| 右手 | `velvet-dual-firmware` | `velvet_right_dongle.uf2` |
| 左手 | `velvet-dual-firmware` | `velvet_left_dongle.uf2` |
| Pad | `pad52840-dual-firmware` | `pad52840_dual.uf2` |

1. 用 DYA 备份 Nano、右手独立模式和 Pad 独立模式的配置。
2. 按 Nano → 右手 → 左手 → Pad 的顺序刷。普通更新不需要 reset。
3. 首次使用时，先在 Dongle 模式停手约 20 秒，再切到独立模式。首次同步以 Nano 为准。

Nano、右手和 Pad 要用同一版，否则键位不会同步。从 BLE 分体版升级时，几台设备要一起换成 ESB 版。**不要刷名称带 `DO-NOT-FLASH` 的文件。**

## 使用

### 切换模式

先按住第一个键，再按住第二个键，至少 2 秒后都松开。设备会重启并记住模式。

| 设备 | 第一个键 | 第二个键 |
| --- | --- | --- |
| Velvet 右手 | 最上排第一个键 | 最上排最后一个键 |
| Pad16 | 左下角 | 第 3 排第 3 个键 |

左手要停止打字几秒才会跟过去。右手独立模式的蓝牙名称是 `Velvet Pro`。

### 改键

用 Chromium 内核浏览器打开 [DYA Studio](https://studio.dya.cormoran.works/)。Dongle 模式连接 Nano，独立模式连接右手或 Pad。

- 改动要先**保存**，再切换模式才会同步，不会实时传递。
- 在 Nano 保存后，停手约 10 秒再切换；从独立模式切回后，停手约 20 秒。
- 两边改了同一个键，以 Nano 为准。

完整规则见 [键位同步说明](src/keymap_sync/README.md)。

## 其他键盘怎么用

**先更新 BL，再移植固件。** 双镜像需要 nRF52840 和足够大的 UF2 写入范围，nice!nano 请先按[上面的步骤](#更新-nicenano-的-bl)更新到 0.9.2。

这个分支**不是可以直接加进 `west.yml` 的通用模块**：构建时会给 ZMK 和 ESB 驱动打补丁，键数、地址和分区也按 Velvet 与 Pad 写死。请按需要选择：

| 需求 | 做法 |
| --- | --- |
| 只要 ESB 分体 | 引用上游模块（方法一） |
| 要双模、防丢键或共用键位 | fork 本分支后移植（方法二） |

两种方法都没有在其他键盘上实测。

### 方法一：只引用上游 ESB 模块

在自己的 `config/west.yml` 中加入本分支使用的版本：

```yaml
manifest:
  projects:
    - name: zmk-feature-split-esb
      url: https://github.com/damex/zmk-feature-split-esb
      revision: ca139eb679ffb091d04943a5bcb383c44c5af556
      import: true
```

左右手和接收器的 `.conf` 都加上：

```ini
CONFIG_ZMK_SPLIT=y
CONFIG_ZMK_SPLIT_BLE=n
CONFIG_ZMK_SPLIT_WIRED=n
CONFIG_ZMK_SPLIT_ESB=y
CONFIG_ESB_MAX_PAYLOAD_LENGTH=48
```

接收器另加 `CONFIG_ZMK_SPLIT_ROLE_CENTRAL=y`。设备树写法见[上游说明](https://github.com/damex/zmk-feature-split-esb/tree/ca139eb679ffb091d04943a5bcb383c44c5af556)，也可以参考本仓库的 [`esb/radio.overlay`](esb/radio.overlay)。这种方式不含本分支的双模、左手重发修复和键位同步。

### 方法二：fork 本分支

```bash
git clone -b codex/pad52840-dual-esb https://github.com/S7venYoung/zmk-elashvelvet.git
```

在 GitHub 上 fork 时取消勾选“仅复制默认分支”，再把 `codex/pad52840-dual-esb` 设为 fork 的默认分支，Actions 才会列出全部工作流。然后至少修改：

| 内容 | 文件 |
| --- | --- |
| 键盘定义和默认键位 | `boards/shields/`、`config/` |
| ESB 地址，**必须换成自己的** | `esb/radio.overlay` 的 `base-address`、`esb/adapter.py` 的 `HOST_ADDRESS` |
| 左手跟随用的蓝牙信标 UUID，**必须更换** | `velvet/dual/link.h` |
| 键数和设备编号（现为 61 + 16 = 77 键） | `esb/adapter.py`、`src/keymap_sync/ks_core.h` |
| 切换模式的按键位置 | `velvet/dual/policy.h` |
| Flash 分区和同步区地址 | `velvet/dual/layout.h`、`CMakeLists.txt` |
| 构建目标和检查项 | `velvet/dual/prepare_build.py`、`velvet/dual/collect.py`、`build.yaml` |

SoftDevice 或 BL 与 nice!nano 不同时，还要修改 `velvet/dual/selector.c` 和 `selector.ld`，否则可能无法启动。没有屏幕的键盘要去掉 `nice_view_custom` 和主题配置。

移植后先跑通测试，再准备好 SWD 恢复手段刷第一台设备。

## 构建

固件只用 GitHub Actions 手动构建，推送不会触发：**Actions → Build ESB dual images and shared Nano → Run workflow**，选择本分支和目标。

| `target` | 构建内容 |
| --- | --- |
| `all` | 全部设备 |
| `velvet` | 左手和右手 |
| `pad` | Pad 和 Nano |
| `nano` | 仅 Nano |

键位同步的逻辑测试可以在电脑上运行：

```bash
sh src/keymap_sync/tests/run.sh
```

## 文档

- [修复历史和未验证项](docs/fix-history.md)
- [键位同步规则](src/keymap_sync/README.md)
- [ESB 协议、限制和诊断](esb/README.md)
- [Velvet 双镜像和分区](velvet/dual/README.md)
- [Pad16 使用、灯效和分区](pad/dual/README.md)
- [Nano Bootloader](bootloader/README.md)
- [历史 BLE 版资料](docs/legacy-ble.md)

## 致谢

- [damex/zmk-feature-split-esb](https://github.com/damex/zmk-feature-split-esb)：ESB 分体传输
- [badjeff/zmk-feature-split-esb](https://github.com/badjeff/zmk-feature-split-esb)：MPSL 时隙辅助代码
- [cormoran](https://github.com/cormoran)：ZMK DYA 分支和 DYA 模块
- [DoctorWangWang/dactyl-pro-ball-v2](https://github.com/DoctorWangWang/dactyl-pro-ball-v2)：键位同步流程参考
- [Adafruit nRF52 Bootloader](https://github.com/adafruit/Adafruit_nRF52_Bootloader)
