# imagent-bridge

面向已越狱 **iOS 7 iPad Air（`arm64`）** 的无界面 IPA 触发器与 DEB 系统插件组合，提供以下核心能力：

- **iMessage 本地激活与 `bot@local` 收发桥接**：在 `MobileSMS` 与 `imagent` 中按需激活本地 iMessage 账号状态、跳过 Apple ID 登录向导，并将发往 `bot@local` 的消息经由本地守护进程环回注入为下行消息。
- **底部通知横幅与顺序播报**：由后台守护进程与 `BulletinBoard` 插件依次推送 `"hello"` → `"你"` → `"成功"`，并在 SpringBoard 中将横幅劫持至屏幕底部呈现（支持横竖屏自适应、向下滑手势关闭、软键盘自动避让）。
- **无界面触发与双态 iOS 7 桌面图标切换**：点击桌面图标即触发无界面开关与状态同步，在**剪影小人持锤凿敲击绿色信息气泡**（关闭态）与**气泡爆炸、小人被弹飞**（激活态）两套 iOS 7 圆角矩形图标之间即时切换。

---

## 目录结构

源码目录 `src/` 保持严格扁平结构（仅包含一层功能子目录），所有工具链与校验脚本均采用原生 TypeScript（Node.js `>= 22.18.0` 零外部依赖直接运行），构建时在 `/tmp/imagent-build.*` 沙盒完成，不污染工作区：

```text
.
├── package.json                                # Node.js >=22.18 统一脚本入口（零 npm install）
├── tsconfig.json                               # TypeScript 严格类型检查配置（ES2022 / NodeNext）
├── Makefile                                    # Linux/macOS/WSL 快捷构建与测试入口
├── scripts/
│   ├── build-ios7.ts                           # Windows 11 + WSL2 / Linux / macOS 统一自举编译入口
│   ├── build.sh                                # 沙盒外置 Theos 编译并打包 .ipa 与 .deb
│   └── verify-packages.ts                      # Track 2 产物校验（纯 Node ZIP 解析、arm64 Mach-O、minOS 7.0、plist、图标、DEB）
├── tests/
│   ├── Makefile                                # C 核心单测与规范校验 Makefile
│   ├── run-tests.ts                            # 跨平台测试入口（Windows 宿主机 + WSL2 / Unix）
│   ├── test_message_core.c                     # iMessage 激活状态机与收发编解码单测
│   ├── test_banner_core.c                      # 底部横幅布局、旋转、键盘避让、下滑关闭单测
│   ├── test_daemon_core.c                      # 守护进程 HTTP 路由、顺序播报、单实例锁单测
│   └── test_repo_conventions.ts                # 扁平目录、plist、10 张图标与跨模块协议一致性校验
├── .github/workflows/test.yml                  # GitHub Actions 双轨 CI（Ubuntu + Windows）与产物自动打包
└── src/
    ├── Makefile                                # Theos 顶层构建配置（iOS 7.0 arm64）
    ├── control                                 # Debian 插件包元信息（com.local.imagentbridge）
    ├── main.m                                  # 无界面触发器 App 入口（ImagentBridge）
    ├── com.local.messagebulletindaemon.plist   # LaunchDaemon 配置（com.local.messagebulletindaemon）
    ├── Resources/                              # App Info.plist 与双态 iOS 7 图标（共 10 张 PNG）
    ├── daemon/                                 # 后台守护进程（message_bulletin_daemon，端口 8788）
    ├── message/                                # MobileSMS / imagent 插件（ImagentMessage.dylib，端口 8789）
    ├── bulletin/                               # BulletinBoard 插件（MessageBulletin.bundle）
    └── tweak/                                  # SpringBoard 底部横幅与双态图标插件（ImagentTweak.dylib）
```

---

## 环境准备

### 1. Windows 11 开发主机（推荐）

本仓库的所有构建、测试与包校验脚本均只依赖 Node.js 内置模块，在 Windows 11 上无需 `npm install` 即可直接执行。

1. **安装 Node.js `>= 22.18.0`**（推荐 Node.js 24 LTS，原生支持直接运行 `.ts` 文件）：
   ```powershell
   winget install OpenJS.NodeJS.LTS
   node -v
   ```

2. **安装并初始化 WSL2 Ubuntu**（用于在 Windows 11 上交叉编译 iOS 7 `arm64` 目标与运行 C 单元测试）：
   ```powershell
   wsl --install -d Ubuntu
   wsl --status
   ```
   进入 WSL Ubuntu 后安装基础编译与打包工具：
   ```bash
   sudo apt-get update
   sudo apt-get install -y --no-install-recommends \
     build-essential clang ca-certificates curl dpkg fakeroot git \
     make perl unzip xz-utils zip zstd
   ```

3. **代理与网络配置提示（可选）**：
   - 如 Windows 11 宿主机开启了本地代理且 WSL2 NAT 模式下无法连通外部网络，可在 `%UserProfile%\.wslconfig` 中启用镜像网络模式：
     ```ini
     [wsl2]
     networkingMode=mirrored
     ```
     保存后在 PowerShell 中执行 `wsl --shutdown` 使配置生效。
   - 此外，执行 `npm run build:ios7` 时，脚本会自动检测 WSL 内缺失的 Theos、iPhoneOS 11.4 SDK、Linux iOS Clang 工具链与 `ldid`，优先在 **Windows 宿主机侧**下载至项目 `.theos-cache/` 目录并自动解压装配，并通过内存 LF 管道向 WSL 传入 `scripts/build.sh`（自动设置 `WSL_UTF8=1`，彻底避免 Windows Git CRLF 换行符导致的 `set: pipefail\r` 报错）。

### 2. Linux / macOS 开发主机

- **Node.js**：安装 Node.js `>= 22.18.0`（推荐 Node.js 24）。
- **Linux（Ubuntu / Debian）依赖**：
  ```bash
  sudo apt-get update
  sudo apt-get install -y --no-install-recommends \
    build-essential clang ca-certificates curl dpkg fakeroot git \
    make perl unzip xz-utils zip zstd
  ```
- **macOS 依赖**：
  ```bash
  xcode-select --install
  brew install dpkg fakeroot ldid xz
  ```
- **Theos 与 SDK**：`npm run build:ios7` 会自动检查 `$THEOS`、`~/theos`、`/opt/theos`；若尚未安装，将自动自举下载并缓存至 `.theos-cache/` 装配到 `~/theos`，无需手工配置。

---

## 编译与双轨验证

### 本地命令（Windows 11 PowerShell / Linux / macOS 通用）

| 命令 | 等价 `make` 命令 | 说明 |
| :--- | :--- | :--- |
| `npm test` | `make test` | **Track 1**：在 Windows 11 上先于宿主机原生运行 `tests/test_repo_conventions.ts`，随后自动探测 WSL2 编译运行全部 C 核心单测（`test_message_core`、`test_banner_core`、`test_daemon_core`）；在 Linux/macOS 上直接执行 `make -C tests test`（支持 `CC=clang`）。 |
| `npm run test:conventions` | — | 仅在当前宿主机运行规范、扁平目录、`Info.plist` 与 10 张双态 PNG 图标校验（也可执行 `node tests/run-tests.ts --conventions-only`，无需 WSL）。 |
| `npm run build:ios7`（或 `npm run build`） | `make build` | **Track 2**：通过 `node scripts/build-ios7.ts` 自举检测并调用沙盒外置构建（`/tmp/imagent-build.*`，`TARGET=iphone:clang:11.4:7.0`，`ARCHS=arm64`），同时生成 `packages/ImagentBridge.ipa` 与 `packages/com.local.imagentbridge_1.0.0_iphoneos-arm.deb`，不污染 `src/`。 |
| `npm run verify:packages` | — | 运行 `node scripts/verify-packages.ts`，纯 Node 解析 IPA ZIP 并校验 DEB（Windows 下自动通过 WSL `dpkg-deb`），验证 5 个 `arm64` Mach-O 二进制与 `minOS=7.0`、`Info.plist`、10 张双态图标尺寸、DEB `DEBIAN/{control,postinst,prerm}` 权限与 `src/` 扁平无污染状态。 |
| `npm run verify` | `make verify` | 一键顺序执行 Track 1 测试 + Track 2 编译打包 + `verify-packages.ts` 全量校验。 |
| `npm run clean` | `make clean` | 清理 `packages/` 与测试临时目录。 |

### 构建产物

执行 `npm run build:ios7` 或 `npm run verify` 后，在 `packages/` 目录下生成两个目标包：

1. `packages/ImagentBridge.ipa`
   - Bundle ID：`com.local.imagentbridge`（桌面显示名：`信息激活`，`MinimumOSVersion=7.0`，`UIApplicationExitsOnSuspend=true`）
   - 内含 `Payload/ImagentBridge.app/ImagentBridge`（`arm64` 可执行文件）、`Info.plist` 及 10 张双态图标 PNG。
2. `packages/com.local.imagentbridge_1.0.0_iphoneos-arm.deb`
   - 包名：`com.local.imagentbridge`（版本 `1.0.0`，架构 `iphoneos-arm`，依赖 `mobilesubstrate`）
   - 安装内容：
     - `/Library/MobileSubstrate/DynamicLibraries/ImagentMessage.{dylib,plist}`
     - `/Library/MobileSubstrate/DynamicLibraries/ImagentTweak.{dylib,plist}`
     - `/System/Library/BulletinBoardPlugins/MessageBulletin.bundle/{MessageBulletin,Info.plist}`
     - `/usr/local/bin/message_bulletin_daemon`
     - `/Library/LaunchDaemons/com.local.messagebulletindaemon.plist`

### 通过 GitHub Actions 双轨 CI 自动构建与下载

仓库已配置 `.github/workflows/test.yml`（`Dual-Track Verification & iOS 7 arm64 Build`，Node.js 24），在推送到 `main` / `feat/**`、创建或更新 Pull Request、或手动触发 `workflow_dispatch` 时自动运行：

- **Track 1: Unit & Architecture Tests (Ubuntu)**：执行目录与隔离检查、GCC / Clang 双编译器单测、ASan + UBSan 内存检查、`node tests/test_repo_conventions.ts` 以及 TypeScript 类型检查；
- **Track 1: Windows 11 Host Tooling & Typecheck (Windows)**：在 `windows-latest` 上验证 `node tests/run-tests.ts --conventions-only`、`node tests/test_repo_conventions.ts` 与 TypeScript 类型检查；
- **Track 2: iOS 7 arm64 Theos IPA + DEB Build (Ubuntu)**：自动缓存并装配 Theos + `iOSToolchain-x86_64` + `iPhoneOS11.4.sdk`，运行 `node scripts/build-ios7.ts`、`node scripts/verify-packages.ts` 与 `otool -hv`，并上传 Workflow Artifact **`imagent-bridge-ios7-arm64-packages`**（内含 `ImagentBridge.ipa` 与 `com.local.imagentbridge_1.0.0_iphoneos-arm.deb`），可直接从 Actions 页面下载安装。

---

## 真机安装与使用方法（已越狱 iOS 7 iPad Air）

> 前置条件：设备为已越狱的 iOS 7.x `arm64` 设备（如 iPad Air），已安装 **Cydia Substrate（MobileSubstrate）**；安装未签名 IPA 时需安装 **AppSync Unified**。

### 1. 安装 DEB 插件包

将 `packages/com.local.imagentbridge_1.0.0_iphoneos-arm.deb` 拷贝到设备（例如在 Windows PowerShell 或 Linux/macOS 终端通过 `scp` 传至 `/tmp/`）：

```bash
scp packages/com.local.imagentbridge_1.0.0_iphoneos-arm.deb root@<iPad_IP>:/tmp/
```

SSH 登录设备后执行安装并重启 SpringBoard 与 `imagent`：

```bash
ssh root@<iPad_IP>
dpkg -i /tmp/com.local.imagentbridge_1.0.0_iphoneos-arm.deb
killall -9 SpringBoard imagent
```

- `postinst` 脚本会自动创建 `/var/mobile/MessageBridge` 目录、修正权限，并通过 `launchctl` 加载 `/Library/LaunchDaemons/com.local.messagebulletindaemon.plist`（服务标签 `com.local.messagebulletindaemon`，开机自启并保活）。
- 如需卸载，执行：
  ```bash
  dpkg -r com.local.imagentbridge
  killall -9 SpringBoard imagent
  ```

### 2. 安装无界面 IPA 触发器

任选以下方式之一安装 `packages/ImagentBridge.ipa`：

- **AppSync Unified + Filza / 爱思助手**：在 Windows 11 上通过爱思助手导入安装，或将 `ImagentBridge.ipa` 传至设备后使用 Filza 直接点击安装。
- **`ideviceinstaller`**：
  ```bash
  ideviceinstaller -i packages/ImagentBridge.ipa
  ```

### 3. 触发与日常使用

1. **初始状态**：桌面显示名为「信息激活」的应用图标，样式为**剪影小人持锤凿敲击绿色信息气泡**（iOS 7 圆角矩形）。
2. **点击触发激活**：
   - 点击桌面图标进行无界面触发（应用立即退出，不弹出前景窗口）；
   - 桌面图标即时切换为**气泡爆炸、小人被弹飞**的激活态；
   - 激活本地 iMessage 账号状态（打开系统「信息」App 时跳过登录向导并允许发送）；
   - 屏幕底端依次弹出三条通知横幅：`"hello"` → `"你"` → `"成功"`（默认间隔 1300 ms；支持横竖屏实时重排、向下滑动关闭，以及弹出键盘时自动上移避让）。
3. **点击关闭还原**：再次点击桌面图标，桥接切回关闭状态，桌面图标立即恢复为初始样式。
4. **`bot@local` 本地消息桥接**：在激活状态下，于系统「信息」App 中向 `bot@local` 发送任意文本，插件会将其转发至守护进程并在短时间内自动回注 `"收到: <原文>"` 作为下行消息。

---

## 本地调试接口与日志

以下接口仅监听设备本地回环地址 `127.0.0.1`，可在 SSH 登录设备后使用 `curl` / `nc` 直接调试：

### 1. 守护进程 HTTP 接口（`127.0.0.1:8788`）

- **健康检查与当前开关状态**（`GET /health`）：
  ```bash
  curl -s http://127.0.0.1:8788/health
  # 返回示例: {"ok":true,"active":true}
  ```

- **手动触发激活与顺序通知播报**（`POST /trigger`）：
  ```bash
  curl -s -X POST http://127.0.0.1:8788/trigger
  # 返回示例: {"ok":true,"active":true,"triggered":true,"sequence":["hello","你","成功"]}
  ```

- **模拟上行消息并触发 `bot@local` 自动回复**（`POST /uplink`）：
  ```bash
  curl -s -X POST http://127.0.0.1:8788/uplink \
    -H 'Content-Type: application/json' \
    -d '{"recipient":"bot@local","text":"测试消息"}'
  # 返回示例: {"ok":true,"queued":true,"sender":"bot@local","text":"收到: 测试消息"}
  ```

### 2. `imagent` 下行注入端口（`127.0.0.1:8789`）

`ImagentMessage.dylib` 在 `imagent` 进程内监听 `127.0.0.1:8789`，接收单行 JSON（以 `\n` 结尾）或带 JSON Body 的 HTTP POST，直接将消息注入系统「信息」数据库与会话界面：

```bash
printf '{"sender":"bot@local","text":"hello from 8789"}\n' | nc 127.0.0.1 8789
```

### 3. 运行文件与日志路径

- 运行目录：`/var/mobile/MessageBridge/`
- 守护进程日志：`/var/mobile/MessageBridge/daemon.log`
- 持久化开关状态：`/var/mobile/MessageBridge/.state`（`1` 表示激活，`0` 表示关闭）
- 最新通知载荷：`/var/mobile/MessageBridge/.notify.plist`
- 单实例锁文件：`/var/mobile/MessageBridge/daemon.pid`

查看实时日志：

```bash
tail -f /var/mobile/MessageBridge/daemon.log
```
