# NiNi SlimeNRF Tracker 固件

> 基于 SlimeNRF 生态的 nRF52833 全身追踪器固件 —— ICM-45688 + QMC5883P 磁力计、三共阴 LED、ESB OTA。

[预编译固件见 Releases](https://github.com/mingyuefenglou/SlimeVR-Tracker-nRF/releases) ｜ 配套 [Receiver 固件](https://github.com/mingyuefenglou/SlimeVR-Receiver-nRF) ｜ [Bootloader](https://github.com/mingyuefenglou/Adafruit_nRF52_Bootloader)

[![build](https://github.com/mingyuefenglou/SlimeVR-Tracker-nRF/actions/workflows/workflow.yml/badge.svg?branch=main)](https://github.com/mingyuefenglou/SlimeVR-Tracker-nRF/actions/workflows/workflow.yml)
![NCS](https://img.shields.io/badge/NCS-v3.4_LTS-00A9CE)
![MCU](https://img.shields.io/badge/MCU-nRF52833-333333)
![license](https://img.shields.io/badge/license-Apache--2.0_/_MIT-lightgrey)

## 特性

| 模块 | 说明 |
|---|---|
| **传感** | ICM-45688 主 IMU（走 ICM-45686 驱动；加计 100Hz / 陀螺 400Hz）· QMC5883P 磁力计 100Hz · 驱动白名单裁剪（备料兼容 LSM6DSV / QMC5883L / MMC5983MA）· IMUCLK 32.768kHz 门控（`pwmclock`） |
| **LED** | 三通道语义引擎（状态轨 ∥ 链路轨并行）；20s 墙钟栅格，多台 tracker 与 receiver **同相同闪**；日常灯语表；`ledbright` / `ledmap` 运行期可调；静止 ≥3 分钟自动降到约 1% 峰 |
| **功耗** | WOM 睡眠（运动唤醒）· 充满 10 分钟自动关机 |
| **稳健** | 错误自愈重启（防 boot-loop）· 崩溃诊断（GPREGRET2 存原因、开机日志回放）+ 配套 BL 崩溃恢复策略（0xE4）· 按键 30ms 去抖 |
| **升级** | ESB OTA + UF2 双路；配套 [Adafruit BL](https://github.com/mingyuefenglou/Adafruit_nRF52_Bootloader)（v14+：崩溃后 60s 兜底自动回 APP） |

## 分支说明

| 分支 | 用途 |
|---|---|
| `main` | **主分支**——稳定发布线，上板验证通过的版本；日常刷机和 Releases 都从这里出 |
| `NiNi_Slime_5883` | **开发分支**——板级定制与功能开发在这里提交，上板验证后合入 `main` |
| `nini-integrated` | **集成分支**——「上游 jiting 最新 tip + 我方功能」的集成工作线；跟进上游更新时先在这里集成验证。目前与 `main` 同一提交 |
| `dev` | jitingcn 上游镜像（只读，不在此开发）——比对差异、跟进上游修复 |
| `bak/old-nini-5883` | 旧线存档（2026-12 集成线合入前的开发线终点，只读） |

开发流程：日常在 `NiNi_Slime_5883` 提交 → 上板验证 → 合入 `main` 发布；上游更新走 `nini-integrated` 集成。

## 项目来源

本固件沿袭并致谢以下项目：

* [SlimeVR/SlimeVR-Tracker-nRF](https://github.com/SlimeVR/SlimeVR-Tracker-nRF) —— 官方上游，SlimeVR 生态的奠基工作
* [LyallUlric/Stacked-SmolSlime](https://github.com/LyallUlric/Stacked-SmolSlime) —— 叠层 Promicro 路线
* [jitingcn/SlimeVR-Tracker-nRF](https://github.com/jitingcn/SlimeVR-Tracker-nRF) —— 本仓的直接基底（dev @ 9099079d，含 VQF 调参、TDMA、ESB OTA、事件遥测、多板支持等大量改进）

本仓在其上做板级移植与传感器补充，上游演进会持续跟进。

## 主要差异（相对 jiting 上游）

* **板级**：新增板 `nini_slimevr_uf2`（nRF52833、三共阴 LED、QMC5883P）；驱动白名单裁剪，只编本板用得到的驱动；加计 ODR 对齐 100Hz
* **传感器**：ICM-40608 驱动移植（默认不编入，`CONFIG_SENSOR_DRV_ICM40608` 按需开启）；ICM-42686 滤波配置（UI 低通 + 陀螺 AAF ≈213Hz）；MMC5983MA 调优（200Hz 带宽档、SET/RESET 等待 500µs、软件饱和拒收）；IMUCLK 门控——P0.02 输出 32.768kHz 时钟，auto 模式下探测到 ICM-42688 / 42686 / 45686 / 45688 自动开启，也可 `pwmclock on|off|auto|status` 手动控制
* **日常灯语**：`CONFIG_NINI_LED_DAILY`（仅本板开启，其它板与上游逐位一致）——见下文「LED 状态机」
* **按键**：SW0 阶梯长按 + 连击手势，30ms 去抖——见下文「按键手势」
* **错误自愈重启**：持续硬件错误自动重启，带防 boot-loop 防护
* **崩溃诊断与恢复**：GPREGRET2 记录致命错误原因；健康运行后崩溃走 0xE4，配套 BL 自动恢复——见下文
* **充满 10 分钟自动关机**
* **换信道跟随**：`CONFIG_NINI_CHANNEL_FOLLOW`（仅本板开启）——通告期间不切、receiver 静默后轻量切、确认后才存，见下文
* **dev 诊断**：`CONFIG_NINI_DIAG`（默认关）隔离的 `restdump` / `resttrace` / `otamark`

## 事件遥测（Tracker events）

配套 receiver 固件可通过其 `scripts/hid_cmd.py` 客户端上报：校准生命周期、tracker 静息、融合静息、已完成的按键组、电源生命周期通知（订阅与校准监视见 [receiver 事件指南](https://github.com/mingyuefenglou/SlimeVR-Receiver-nRF#tracker-events)）。

`Tracker event telemetry` Kconfig 菜单提供四个相互独立的编译期开关，**默认全开**：

| 选项 | 上报内容 |
|---|---|
| `CONFIG_TRACKER_EVENT_CALIBRATION` | 校准生命周期、进度与结果 |
| `CONFIG_TRACKER_EVENT_TRACKER_REST` | tracker 运动/静息状态 |
| `CONFIG_TRACKER_EVENT_FUSION_REST` | VQF/EqF 静息检测状态 |
| `CONFIG_TRACKER_EVENT_POWER` | 电源意图、开机/唤醒、看门狗复位 |

例如 `CONFIG_TRACKER_EVENT_FUSION_REST=n` 只关融合静息上报（含其重复与心跳）。这些开关**只影响遥测**，不改变融合、静息检测、校准、传感生命周期与电源管理时序；按键组事件独立于这四个开关，始终可用。

这是**有界、尽力而为**的通道，不是可靠的动作日志：静息上报是「当前观测」，按键组是「离散动作」。`BOOT` / `WAKE` 在早期开机分类后延迟 3 秒；`WAKE` 仅指硬件 SYSTEMOFF 唤醒。检测到硬件看门狗复位会附带 `WATCHDOG_RESET`；retained 里的历史信道诊断不当作当前故障的证据。

**电源语义**：

- `WILL_WOM` 在真正入睡前**至少提前 5 秒**排队；除非完整预告期要求更晚入睡，否则保留原空闲截止时刻。运动或其它资格中断会撤回这一可逆请求并发出 `WOM_CANCELLED`；「等 ESB/status 就绪」的等待不会发布过早的意图
- 「等 ESB/status 就绪」的 30 秒回退预算**每次开机只计一次**，从首次到达原空闲截止的未就绪睡眠尝试起算；取消或重排不续期。在该截止前被打断的提前警告，不改变下一个空闲超时斜坡的锚点
- IMU 斜坡与活动超时的 Kconfig 下限为 **5000 ms**（与预告下限对齐）；公告/取消日志含强制模式、截止时刻与剩余提前量
- `WILL_SHUTDOWN` / `WILL_REBOOT` 在各子系统拆除前获得**最长 500 ms** 的发送机会。电源意图不保证迁移已完成；无线准入与有限重复也不保证送达——紧急看门狗复位与突然断电等不到通知送达

## SDK 与编译环境

`west.yml` 选定 [jitingcn/sdk-nrf](https://github.com/jitingcn/sdk-nrf) `v3.4-branch`（跟随分支；NCS v3.4 LTS 基）。

构建需要 **Zephyr SDK 1.0.1 GNU**（`zephyr/gnu`，GCC 14.3.0）与 **Python 3.12**；固件用 Picolibc，CI 在 Ubuntu 24.04 上跑。固件依赖该 SDK fork 的 ESB 扩展与 USB 修复，官方 NCS 不能直接替换。

```bash
west init -l app
west update
export ZEPHYR_SDK_INSTALL_DIR=/opt/zephyr-sdk-1.0.1
west build -b nini_slimevr_uf2 -d build -s app --sysbuild --pristine -- \
  -DBOARD_ROOT=$PWD/app
# 产物：build/app/zephyr/zephyr.uf2 / .hex / .elf
```

**dev 诊断（可选，默认关）**：`CONFIG_NINI_DIAG` 默认 `n`，`restdump`（传感器/电源轨迹打印）/ `resttrace`（静息翻转轨迹）/ `otamark`（读 OTA RAM 引擎阶段标记）默认**不编译进正式固件**。只在抓现场时用独立片段开启，**不要写进 `prj.conf`**：

```bash
west build -b nini_slimevr_uf2 -d build -s app --sysbuild --pristine -- \
  -DBOARD_ROOT=$PWD/app -Dapp_EXTRA_CONF_FILE=$PWD/app/nini_diag.conf
```

## 按键手势（SW0 阶梯长按）

电源动作全部由**长按**触发：三档时间错开、LED 颜色各异、罕用档留足余量防误触，**重启是最后手段、必须按到底**。OTA 升级中全部电源手势被屏蔽。

| 手势 | 时间窗 | LED | 动作 |
|---|---|---|---|
| 单击 | 快按快松（<1.2s） | 按下即亮（蓝），松手灭 | 无电源动作（仅上报服务器） |
| 2 连击 | 末次松手后 1s 结算 | 🟢 绿闪 150/150 ×2 | IMU 零偏校准 |
| 3 连击 | 同上 | 🔵 蓝闪 150/150 ×3 | 清除配对（**写 NVS 持久**——重启/刷机不复活旧配对） |
| 长按·关机区 | 1.2s 起 | 🟢 **仅绿**快闪 100/100 | 预告「松手即关机」（独占三灯，其余灯全灭） |
| 松手 | **2s ~ 6s** | 🌈 全彩渐灭 1.5s | **关机（睡眠）· 常用** |
| 松手 | 1.2s ~ 2s | 🔴 红闪 200/600 | 取消（宽限窗，反悔机会） |
| 长按·DFU 区 | 6s 起 | 🔵 **仅蓝**快闪 100/100 | 预告「松手进升级模式」（独占三灯） |
| 松手 | **6s ~ 10s** | 🌈 全彩渐灭 1.5s | **进 DFU（UF2 升级模式）· 罕用** |
| 长按·重启区 | 10s 起 | 🔴 **仅红**快闪 100/100 | 预告「按满即重启」（独占三灯） |
| 松手 | 10s ~ 12s | 🔴 红闪 200/600 | 取消（重启必须按满，防误触） |
| 按满 | **12s** | 🌈 全彩渐灭 1.5s | **★ 重启（最后手段）★** |
| OTA 升级中 | 任意 | 长按 → 🟢 绿三角一次；连击 → 🔴 红双闪 | 关机 / DFU / 重启 / 连击动作全屏蔽 |

档位预告按住即出、颜色只在 1.2s / 6s / 10s 切换——常用关机（2s 即触发）与罕用的 DFU / 重启之间留足间隔，不易误触。松手落在动作窗即播全彩渐灭 1.5s 表示触发成功，动画播完才执行动作。按键带 30ms 去抖：抖动与毛刺不进业务与 LED，长按时长从边沿时刻起算。

## 错误自愈重启（防 boot-loop）

持续硬件错误（传感器错误、系统级错误等）会自动重启自愈，带多重防护防止「反复/不断重启」：

- 只监控传感器 / 系统错误；ESB 链路瞬断属正常现象，不触发
- 错误须**连续存在 10s** 才动作——滤掉瞬时抖动，开机初始化阶段也不会误判
- OTA 升级中冻结监控，绝不在升级传输中重启
- 每次自愈重启计数 +1（跨重启保持）；**累计 5 次**后停止自动重启，保持错误红灯状态等手动恢复（长按 12s 重启 / 断电）
- **连续 60s 无错误**计数自动清零——瞬时故障自愈不累积封禁

## 换信道跟随（NINI，软切换，v40）

receiver 通告换信道（自动避让，或串口 `send all channel <n>`）时，本固件**不立即切换**：

1. **收到通告 → ISR 只入队，连接线程记目标并照常工作**。上游做法是立刻整模块重初始化并切走，而 receiver 要 3 秒后才开始切换。v39 起使用 SET/CLEAR/NORMAL/PONG/PING_MISS 事件队列（深度 8）与 `nini_announce_seq`；ISR 不改状态、不落盘。同信道通告不搬 RF，静默后直接进入验证/落盘流程。
2. **快探测 + 证明闭环**：稳态（IDLE、ARMED 前 1s）普通 PING 调度与 v38 完全一致（约 1s 窗口照常发包；上一 PING 未回不再阻塞下一窗口）；ARMED 满 1s 的快探测窗口、RETUNING、PROBING 与 CONFIRMED 等待 NORMAL 期间，follow 独占 PING：普通 `connection_service_ping` 返回 25ms 且不发包、不消费 `ping_resync_requested`，follow 自己在旧信道每 ~120ms 发轻量快探测 PING（专用 110ms 短超时、入队 MISS、不覆盖在途 PING）；follow 探测/证明 PING 超时只唤醒连接线程，不再注入普通 PING resync，普通 PING 长超时也不推 MISS。2 个 MISS + 距最后通告 ≥350ms + 最小 arm 龄 1200ms → 设频前按 `announce_seq` 精确复核（队列里的普通 PONG/MISS 不再误杀 retune，新通告反证则回退重判）。切到目标后 **PROBING 每 35ms 持续发证明 PING**（仅 `!ping_pending` 时发），目标信道首个合法 PONG 进 CONFIRMED；随后优先由通用 `channel_found` 块恢复 NORMAL/TDMA 数据面，**数据恢复后**才在 `esb_radio_lock` 之外写 NVS，保存成功才播一次全彩单脉冲 `LED_HOP_SUCCESS`（300ms 亮 + 50ms 灭；配对/校准仍用 4 脉冲 `LED_SUCCESS`）。切台会清掉旧信道的 `channel_confirmed`/命令回显/延迟历史与 `channel_wait_normal` 证明。
3. **终态与灯**：NVS 3 次真实重试（写完成后 250/1000ms 退避，重试不再播 PARTIAL）；确认后 2s 数据面未恢复（`FINISH_LINK_TIMEOUT`）、3s PROBE 超时或手动 2s 不可达 → 回旧信道一次 + 红双闪；ARMED 连续 3 条旧信道 NORMAL 或 10s 无切换 → 静默 disarm；事件队列溢出只重锚 epoch 保状态，不再回退旧信道。手动 `channel <n>` / `clearchannel` 走 console mailbox + 同一证明/落盘流程：成功一次全彩、失败由 console 一次红双闪，绝不假成功。静息 >3 分钟的静态降亮对 `LED_HOP_SUCCESS` 与 `LED_SUCCESS` 豁免（结果灯保持满量程，其余灯仍保持拍板的 1% 静息降亮）。`test_mode_user_set` 只在状态真正变化时播一次 `LED_SUCCESS`（重复 `test on` 不再追加全彩闪）；test mode 本身仍阻止 WOM 休眠。

显式 `channel 84` 保存 84，`clearchannel` 才恢复 DEFAULT（0xFF）。仅本板启用（`CONFIG_NINI_CHANNEL_FOLLOW`），其它板保持上游行为。

## LED 状态机（三通道并行渲染）

| 命令 | 作用 |
|---|---|
| `ledbright` | 查看全局亮度 |
| `ledbright 30` | **全域最大亮度** 0-100（0=全灭，一改全改，重启保持）。数值=满刻度灯效（开机确认/全彩闪烁）的峰顶占空，**所有灯效输出都受它缩放、任何图案都不会超过它**——设 60 整体变亮到 60、设 10 整体变暗。**默认 25%**（3.3V/1kΩ 电气推算：暗光/卧室不刺眼，白天可用命令调高） |
| `ledmap` | 查看 LED 绑定：物理位 LED1/2/3 各是什么色 |
| `ledmap LED1 R LED2 G LED3 B` | 全量指派（三位须为 R/G/B 各一次，重复直接拒绝——规避「全指向蓝」矛盾） |
| `ledmap LED1 R` | 单点=交换语义：LED1 与当前占 R 的位对调（永不产生重复） |
| `ledmap reset` | 回板默认 LED1=R LED2=G LED3=B（重启保持） |

**LED 绑定（`ledmap`）**：板载三个物理灯位 LED1/2/3（=dts `pwm-led0/1/2`），默认依次是红/绿/蓝。本板默认引脚映射：**红=P0.09、绿=P0.10、蓝=P0.20**（pwm1 通道 0/2/1）。换用不同色序的 LED 时无需重编固件，用 `ledmap` 改「语义色→物理位」的路由即可，重启保持。共阴 LED、GPIO 经 1kΩ 限流，红色峰值电流约为绿/蓝的 4-5 倍，各灯效已做等观感补偿；全局亮度用 `ledbright` 调。

**运行结构**：状态轨（开机/充电/低电/故障/OTA/校准…）与链路轨（蓝心跳）并行渲染，互不挤占；所有起伏锁定 **20s 墙钟栅格**，等距交替、永不追尾（绿 @0s → 蓝 @10s → 未连接蓝第二拍 @13s）。

**多机同步**：入网后以 receiver 的网络时钟为相位基准（`CONFIG_LED_NETWORK_SYNC`）——同一 receiver 下的多台 tracker 工作绿起伏同起同落，并与 receiver 的在岗绿起伏同相；未同步（未入网）时各走本地墙钟。

### 日常表

| 状态 | 灯 | 表现 | 峰（默认亮度 25% 下占空） |
|---|---|---|---|
| 开机 | 🟢 绿 | 常亮 1.2s | 25% |
| 工作正常 | 🟢 绿 | 起伏 20s：1.2s 升 + 1.2s 降 @0s，之后全灭——与链路心跳等权交替 | 12.5% |
| 链路已连 | 🔵 蓝 | 同款起伏 @10s（与绿反相，两灯等距交替）。判据=已配对且与 receiver 通讯正常 | 12.5% |
| 未连接 | 🔵 蓝 | 连打两次：@10s 与 @13s 各一次同款起伏（「定-定」双击感）——未配对/搜台，或已配对但接收器不在 | 12.5% |
| 配对成功 / 校准完成 | 🌈 全彩 | 闪烁 1.2s（150ms 亮/灭 ×4，`LED_SUCCESS`） | 各 25% |
| 换信道成功 | 🌈 全彩 | 单脉冲 300ms 亮 + 50ms 灭（`LED_HOP_SUCCESS`，链路恢复且 NVS 保存后） | 各 25% |
| 充电中 | 🔴 红 | 5s 循环：1.8s 升 / 2.4s 降 / 0.8s 灭 | 15% |
| 充满（插线） | 🟢 绿 | 同款 5s 循环；持续 10 分钟后自动关机 | 25% |
| 低电 <10% | 🔴 红 | 6s 弱呼吸（750ms 升 / 750ms 降 / 4.5s 灭） | 2% |
| 故障 | 🔴 红（独占） | 每 5s 一次深呼吸（600ms 升 / 600ms 降），只亮红灯 | 10% |
| OTA 中 | 🔵 蓝 | 快呼吸（600ms 升 / 600ms 降 连续）；传输期由 RAM 引擎接管，灯灭 | 17.5% |
| OTA 中按键 | 🟢 绿 | 三角一次（600ms 升 / 600ms 降）=「升级中，手势不响应」 | 17.5% |
| 磁校准中 | 🔴→🟢 | 进度写在颜色里：红满→绿满连续渐变（带 ±10% 微呼吸） | — |
| 服务器 PING | 🔴 红 | 双短闪（200/200/200ms），每 2s 一次，持续 6s | 25% |
| 按住按键 | 🔵→🟢→🔵→🔴 | 阶梯长按预告（独占三灯），见「按键手势」 | — |
| 连击确认 | 🟢 / 🔵 | 150ms 亮/灭 闪 n 次（2 击绿、3 击蓝） | — |
| 静止 ≥3 分钟 | 全灯 | 亮度降到约 1% 峰（动一下立即恢复，OTA 中豁免） | ≈1% |
| 关机 / 重启 / 进 DFU / 远程关机 | 🌈 全彩 | 渐灭 1.5s | 各 25% |
| WOM 睡眠 | — | 全灭 | — |

> 纯色语义：**红=电力域 / 异常**（充电/低电/故障）、**蓝=链路/升级域**（心跳/OTA）、**绿=生命体征/确认**。原琥珀混色已废除（与单色肉眼难辨）。

> **配对记忆 ≠ 已连接**：配对信息存 NVS、跨刷机/重启保留，只决定开机后走「搜台」还是「直连旧接收器」——蓝灯只看链路是否真的活跃（通讯正常=单拍，其余=双拍）。已配对而接收器不在：双拍持续约 5 分钟（连续 300 次 PING 无应答）→ 红独占 → 再 3 分钟自动关机。彻底解除配对 = 3 连击重置（已持久）。开机日志判别：`Pairing`=未配对、`Tracker ID: n`=已配对。

**Receiver 侧**（[固件仓](https://github.com/mingyuefenglou/SlimeVR-Receiver-nRF)）：绿=在岗（20s 起伏，与 tracker 工作绿同形同相）；蓝=通讯域——配对 20Hz 快闪 / 已连常亮（亮度随台数 1→10 从 50%→95% 渐亮）/ 离线灭；每命中一台全彩 1.2s；单击关机所有 tracker 须全部确认离线才全彩（20s 超时红双闪）；按住 SW0 蓝灭 + 绿快闪；故障红常亮。

**Bootloader**（[固件仓](https://github.com/mingyuefenglou/Adafruit_nRF52_Bootloader)）：🔴 **红呼吸**（3s 三角，峰 25%——红 1kΩ 峰值电流 ~1.1mA 最大，压亮防刺眼）=已上电未与电脑通讯（充电器/纯供电/枚举前）；🟢 **绿呼吸**（3s 三角，峰 50%——绿 ~0.2mA 电气弱，峰须高于红）=已建立通讯；🔵 **蓝快闪**（10Hz，50/50ms）=固件写入中；写完 🌈 **全彩闪烁 1.2s**（150ms 亮/灭 ×4）后自动进 APP。BLE OTA：已连接=绿呼吸、广播中=红呼吸。

## 崩溃诊断与恢复（配套 BL v14+）

固件致命错误（fatal）后的去向由 BL 按 `GPREGRET` 魔数决定，本固件在其中加了诊断与分级：

- **诊断**：fatal 时把错误原因写入复位保留寄存器 `GPREGRET2`；下次开机约 5s 的开机日志打印 `Last fatal (retained): reason=N`、复位原因与看门狗计数（打印后清除）。配合 USB 串口日志即可定位「为什么重启」
- **开机 60s 内崩溃**：写 0xE3 → BL 永久 DFU 等待刷机（疑似启动即崩，不再反复重启）
- **健康运行 ≥60s 后崩溃**：写 0xE4 → BL 进 60s 兜底 DFU——期间插上电脑即可刷 UF2，无 USB 则超时自动回 APP（偶发崩溃可自愈，不砖）
- **成套刷写**：0xE4 契约须 BL v14 及以上配套——**先刷 BL、再刷 app**

## 许可

沿袭上游 Apache-2.0 / MIT 双许可，见 `LICENSE-APACHE` / `LICENSE-MIT`。
