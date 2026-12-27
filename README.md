# imagent-bridge（IMBridge）

面向已越狱 **iOS 7 iPad Air（`arm64`）** 的无界面 IPA 触发器（`IMBridge`）与 DEB 系统插件组合（`com.local.imbridge` / `imbridged`），提供以下核心能力：

- **iMessage 本地激活、防弹窗与 `imbridge@air` 交互桥接**：在 `MobileSMS` 与 `imagent` 中按需激活本地 iMessage 账号状态、跳过 Apple ID 登录向导，并在 `imagent` 与 `SpringBoard` 双层屏蔽安装/重启后弹出的 iMessage / Apple ID 密码与验证码提示框（绝不误伤低电量、Wi-Fi 等无关系统弹窗）；统一监听 `imbridge@air`（大小写不限）会话，支持发送 `apps` 查询 `/Applications` 反向扫描映射、发送 `get` 查询当前配置，以及在线热修改横幅配置。
- **「信息」气泡原生 Markdown 与轻量 HTML 渲染**：在 `MobileSMS` 中支持常见 Markdown 与安全过滤后的轻量 HTML 富文本渲染，同时保留底层原始文本，长按复制仍可直接获取干净的原始 JSON 或 Markdown。
- **双层 `banner.plist` 通知横幅定制（`top_offset_ratio` 自适应 + 去图标 + 隐藏标题居中）**：在 SpringBoard 中热加载 `/var/mobile/Library/IMBridge/banner.plist`（`"banner"` 全局默认 + `"apps"` 按应用局部覆盖，同级附带示例 `/var/mobile/Library/IMBridge/banner.json`），对命中 `"apps"` 规则的 App 按 `top_offset_ratio` 自动适配横竖屏与键盘避让、完全去掉通知图标、可选隐藏标题并垂直居中正文（`show_title: false`）及自定义字号/字体；未配置的其他 App 通知完全保持系统原生顶部样式、原图标与原标题。
- **无界面触发、防误删保护与双态 iOS 7 桌面图标切换**：桌面应用名为 **`IM Bridge`**，长按进入抖动模式时左上角不显示 `×`（禁止从桌面长按删除）；点击图标即触发无界面开关与状态同步，在**剪影小人持锤凿敲击绿色信息气泡**（关闭态）与**气泡爆炸、小人被弹飞**（激活态）两套 iOS 7 圆角矩形图标之间即时切换。

---

## 目录结构

源码目录 `src/` 保持严格扁平结构（仅包含一层按目标宿主进程归类的功能子目录），所有工具链与校验脚本均采用原生 TypeScript（Node.js `>= 22.18.0` 零外部依赖直接运行），构建时在 `/tmp/imbridge-build.*` 沙盒完成，产物统一输出至 `dist/`，不污染工作区：

```text
.
├── package.json                                # Node.js >=22.18 统一脚本入口（零 npm install）
├── tsconfig.json                               # TypeScript 严格类型检查配置（ES2022 / NodeNext）
├── Makefile                                    # Linux/macOS/WSL 快捷构建与测试入口
├── scripts/
│   ├── build-ios7.ts                           # Windows 11 + WSL2 / Linux / macOS 统一自举编译入口
│   ├── build.sh                                # 沙盒外置 Theos 编译并输出到 dist/
│   ├── verify-packages.ts                      # Track 2 产物校验（纯 Node ZIP 解析、arm64 Mach-O、minOS 7.0、plist、图标、DEB、install-ipa-deb.ts）
│   └── install-ipa-deb.ts                      # USB (libimobiledevice 1.2.1 + OpenSSH) 一键安装脚本
├── tests/
│   ├── Makefile                                # C 核心单测与规范校验 Makefile
│   ├── run-tests.ts                            # 跨平台测试入口（Windows 宿主机 + WSL2 / Unix）
│   ├── test_message_core.c                     # iMessage 激活状态机与 imbridge@air 收发编解码单测
│   ├── test_richtext_core.c                    # Markdown 解析与轻量 HTML 安全过滤单测
│   ├── test_banner_core.c                      # 双层 banner/apps 规则继承、top_offset_ratio、去图标居中、iMessage 弹窗拦截与手势单测
│   ├── test_daemon_core.c                      # 守护进程 HTTP 路由、/Applications 扫描解析、双层 banner.plist/banner.json、imbridge@air 交互单测
│   └── test_repo_conventions.ts                # 扁平目录、plist、10 张图标与跨模块协议一致性校验
├── .github/workflows/test.yml                  # GitHub Actions 双轨 CI（Ubuntu + Windows）与产物自动打包
└── src/
    ├── Makefile                                # Theos 顶层构建配置（iOS 7.0 arm64）
    ├── control                                 # Debian 插件包元信息（com.local.imbridge）
    ├── main.m                                  # 无界面触发器 App 入口（IMBridge）
    ├── com.local.imbridged.plist               # LaunchDaemon 配置（com.local.imbridged）
    ├── Resources/                              # App Info.plist 与双态 iOS 7 图标（共 10 张 PNG）
    ├── daemon/                                 # 后台守护进程（imbridged，端口 8788）
    ├── imessage/                               # MobileSMS / imagent 插件（IMBridgeIM.dylib + richtext_core + IMBridgeIM.plist，端口 8789）
    ├── bulletin/                               # BulletinBoard 插件（IMBridgeBulletin.bundle / IMBridgeBulletinDataProvider.m）
    └── springboard/                            # SpringBoard 多 App 通知横幅与双态桌面图标插件（IMBridgeSpringBoard.dylib + IMBridgeSpringBoard.plist）
```

---

## 环境准备

### 1. Windows 11 开发主机（推荐）

本仓库的所有构建、测试、校验与安装脚本均只依赖 Node.js 内置模块，在 Windows 11 上无需 `npm install` 即可直接执行。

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
| `npm test` | `make test` | **Track 1**：在 Windows 11 上先于宿主机原生运行 `tests/test_repo_conventions.ts`，随后自动探测 WSL2 编译运行全部 C 核心单测（`test_message_core`、`test_richtext_core`、`test_banner_core`、`test_daemon_core`）；在 Linux/macOS 上直接执行 `make -C tests test`（支持 `CC=clang`）。 |
| `npm run test:conventions` | — | 仅在当前宿主机运行规范、扁平目录、`Info.plist` 与 10 张双态 PNG 图标校验（也可执行 `node tests/run-tests.ts --conventions-only`，无需 WSL）。 |
| `npm run build:ios7`（或 `npm run build`） | `make build` | **Track 2**：通过 `node scripts/build-ios7.ts` 自举检测并调用沙盒外置构建（`TARGET=iphone:clang:11.4:7.0`，`ARCHS=arm64`），生成 `dist/IMBridge.ipa`、`dist/com.local.imbridge_1.0.0_iphoneos-arm.deb` 并拷贝 `dist/install-ipa-deb.ts`，不污染 `src/`。 |
| `npm run verify:packages` | — | 运行 `node scripts/verify-packages.ts`，纯 Node 解析 `dist/IMBridge.ipa` 并校验 `dist/com.local.imbridge_1.0.0_iphoneos-arm.deb`（Windows 下自动通过 WSL `dpkg-deb`），验证 5 个 `arm64` Mach-O 二进制与 `minOS=7.0`、`Info.plist`（含 `CFBundleDisplayName=IM Bridge`）、10 张双态图标尺寸、DEB `DEBIAN/{control,postinst,prerm}` 权限、双层 `banner.plist` / `banner.json` 示例文件生成与旧版 `banner.plist.bak` 升级迁移、`dist/install-ipa-deb.ts` 以及 `src/` 扁平无污染状态。 |
| `npm run verify` | `make verify` | 一键顺序执行 Track 1 测试 + Track 2 编译打包 + `verify-packages.ts` 全量校验。 |
| `npm run install:ios7` | — | 运行 `node scripts/install-ipa-deb.ts`，通过 USB（`libimobiledevice 1.2.1` + `iproxy 49227 -> 22` + OpenSSH stdin 流式传包）一键安装 `dist/` 中的 IPA 与 DEB 并校验 `com.local.imbridged` 已加载。 |
| `npm run clean` | `make clean` | 清理 `dist/` 与测试临时目录。 |

### 构建产物（`dist/`）

执行 `npm run build:ios7` 或 `npm run verify` 后，在 `dist/` 目录下扁平生成 3 个文件：

1. `dist/IMBridge.ipa`
   - Bundle ID：`com.local.imbridge`（可执行名 `IMBridge`，桌面显示名：`IM Bridge`，`MinimumOSVersion=7.0`，`UIApplicationExitsOnSuspend=true`）
   - 内含 `Payload/IMBridge.app/IMBridge`（`arm64` 可执行文件）、`Info.plist` 及 10 张双态图标 PNG。
2. `dist/com.local.imbridge_1.0.0_iphoneos-arm.deb`
   - 包名：`com.local.imbridge`（版本 `1.0.0`，架构 `iphoneos-arm`，依赖 `mobilesubstrate`，含 `Conflicts: com.local.imagentbridge` / `Replaces: com.local.imagentbridge` 实现旧版平滑替换）
   - 安装内容：
     - `/Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.{dylib,plist}`
     - `/Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.{dylib,plist}`
     - `/System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle/{IMBridgeBulletin,Info.plist}`（`CFBundleIdentifier=com.local.imbridge.bulletin`，`NSPrincipalClass=IMBridgeBulletinDataProvider`）
     - `/usr/local/bin/imbridged`（内嵌 Bundle ID：`com.local.imbridged`）
     - `/Library/LaunchDaemons/com.local.imbridged.plist`（Label：`com.local.imbridged`）
3. `dist/install-ipa-deb.ts`
   - 与安装包同目录分发的零依赖一键安装脚本，下载 CI Artifact 解压后可直接运行 `node install-ipa-deb.ts`。

### 通过 GitHub Actions 双轨 CI 自动构建与下载

仓库已配置 `.github/workflows/test.yml`（`Dual-Track Verification & iOS 7 arm64 Build`，Node.js 24），在推送到 `main` / `feat/**`、创建或更新 Pull Request、或手动触发 `workflow_dispatch` 时自动运行：

- **Track 1: Unit & Architecture Tests (Ubuntu)**：执行目录与隔离检查、GCC / Clang 双编译器单测、ASan + UBSan 内存检查、`node tests/test_repo_conventions.ts` 以及 TypeScript 类型检查；
- **Track 1: Windows 11 Host Tooling & Typecheck (Windows)**：在 `windows-latest` 上验证 `node tests/run-tests.ts --conventions-only`、`node tests/test_repo_conventions.ts` 与 TypeScript 类型检查；
- **Track 2: iOS 7 arm64 Theos IPA + DEB Build (Ubuntu)**：自动缓存并装配 Theos + `iOSToolchain-x86_64` + `iPhoneOS11.4.sdk`，运行 `node scripts/build-ios7.ts`、`node scripts/verify-packages.ts` 与 `otool -hv`，并上传 Workflow Artifact **`imbridge-ios7-arm64-packages`**（内含 `IMBridge.ipa`、`com.local.imbridge_1.0.0_iphoneos-arm.deb` 与 `install-ipa-deb.ts`，解压后位于同一目录），可直接从 Actions 页面下载安装。

---

## 真机安装与使用方法（已越狱 iOS 7 iPad Air）

> 前置条件：设备为已越狱的 iOS 7.x `arm64` 设备（如 iPad Air），已安装 **Cydia Substrate（MobileSubstrate）** 与 **OpenSSH**；安装未签名 IPA 时需安装 **AppSync Unified**。

### 方式一：USB 一键脚本安装（推荐，兼容 Windows 11 `libimobiledevice 1.2.1` 与 iOS 7 OpenSSH）

`install-ipa-deb.ts` 仅依赖 Node.js 内置模块，支持以下自动查找与兼容逻辑：
- **安装包路径**：优先查找脚本同目录（适合 `node dist\install-ipa-deb.ts` 或解压 CI Artifact 后运行 `node install-ipa-deb.ts`），不存在时自动回退至 `../dist/`（适合 `npm run install:ios7`）。
- **`libimobiledevice 1.2.1` 工具路径**：按顺序自动查找同目录 `libimobiledevice.1.2.1-r1122-win-x64` → 产物目录 `libimobiledevice.1.2.1-r1122-win-x64` → `%LOCALAPPDATA%\Programs\libimobiledevice.1.2.1-r1122-win-x64` → 系统 `PATH`。（注意：`npm run clean` 会删除整个 `dist/` 目录，放在 `dist\libimobiledevice.1.2.1-r1122-win-x64` 中的工具也会一并被清理；如需长期复用，建议放至 `%LOCALAPPDATA%\Programs\libimobiledevice.1.2.1-r1122-win-x64`。）
- **安装流程**：
  - 使用 `idevice_id -l` 识别唯一连接的 USB 设备；
  - `ipa` / `both` 模式：先尝试通过 `ideviceinstaller -u <id> -U com.local.imagentbridge` 卸载旧版图标（未安装时自动忽略），再调用 `ideviceinstaller -u <id> -i <ipa>` 安装并校验 `Install: Complete`；
  - `deb` / `both` 模式：拉起 `iproxy 49227 22 <id>` 建立 USB 隧道，通过 `ssh -T -p 49227 -o HostKeyAlgorithms=+ssh-rsa -o HostKeyAlias=ipad-<id> -o ConnectTimeout=10 root@127.0.0.1`（兼容 iOS 7 OpenSSH RSA 算法，仅需输入一次 `root` 密码）将 `.deb` 经 stdin 流式写入设备临时文件，自动执行 `export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"`、`dpkg -i`、`dpkg-query` 安装状态核验（`com.local.imbridge`）及 `launchctl list | grep -F com.local.imbridged`。

```powershell
# 1. 在仓库根目录执行（默认 both，同时安装 IPA 与 DEB）
npm run install:ios7

# 2. 在仓库根目录直接运行 dist/ 内的脚本
node dist\install-ipa-deb.ts

# 3. 解压 CI Artifact 后，在解压目录内直接运行
node install-ipa-deb.ts

# 4. 仅安装 IPA 或仅安装 DEB
node dist\install-ipa-deb.ts ipa
node dist\install-ipa-deb.ts deb
```

支持的命令行参数（运行 `node dist/install-ipa-deb.ts --help` 查看完整帮助）：
- `both`（默认）：同时安装 `IMBridge.ipa` 与 `com.local.imbridge_1.0.0_iphoneos-arm.deb`
- `ipa`：仅安装 `IMBridge.ipa`
- `deb`：仅安装 `com.local.imbridge_1.0.0_iphoneos-arm.deb`
- `-h` / `--help`：显示帮助信息

### 方式二：手动安装

#### 1. 手动安装 DEB 插件包

将 `dist/com.local.imbridge_1.0.0_iphoneos-arm.deb` 拷贝到设备并安装：

```bash
scp dist/com.local.imbridge_1.0.0_iphoneos-arm.deb root@<iPad_IP>:/tmp/
ssh root@<iPad_IP> 'export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH" && dpkg -i /tmp/com.local.imbridge_1.0.0_iphoneos-arm.deb && launchctl list | grep -F com.local.imbridged'
```

- `postinst` 脚本会自动：
  - 卸载并清理旧版残留（旧 LaunchDaemon、旧动态库、旧 Bulletin 插件），并将旧 `/var/mobile/MessageBridge/.state` 状态自动迁移至 `/var/mobile/Library/IMBridge/state`；
  - 初始化 `/var/mobile/Library/IMBridge/state`、标准双层 `/var/mobile/Library/IMBridge/banner.plist`（`"banner"` 全局默认 + `"apps"` 局部覆盖，默认含 `com.apple.MobileSMS` 与 `com.apple.mobileslideshow` 两条覆盖规则，属主 `mobile:mobile`，权限 `0644`；若检测到旧版 `banner.plist` 不含 `<key>banner</key>` 或不含 `<key>top_offset_ratio</key>`，会自动备份为 `banner.plist.bak` 并写入新版默认配置），以及同级示例文件 `/var/mobile/Library/IMBridge/banner.json`（属主 `mobile:mobile`，权限 `0644`），同时修正 `root:wheel` 属主和权限；
  - 通过 `launchctl load -w` 加载 `/Library/LaunchDaemons/com.local.imbridged.plist`（服务标签 `com.local.imbridged`，开机自启并保活），并自动重载 `imagent`、`MobileSMS` 与 `SpringBoard`。
- 如需卸载，执行：
  ```bash
  dpkg -r com.local.imbridge
  killall -9 SpringBoard imagent MobileSMS
  ```

#### 2. 手动安装无界面 IPA 触发器

> 提示：如曾安装旧版 IPA（Bundle ID `com.local.imagentbridge`），请先执行 `ideviceinstaller -U com.local.imagentbridge`，或在桌面长按删除旧版「信息激活」图标，否则桌面会出现两个图标。新版 `IM Bridge` 已启用防误删保护，长按进入抖动模式时左上角不会显示 `×`。

任选以下方式之一安装 `dist/IMBridge.ipa`：

- **AppSync Unified + 爱思助手 / Filza**：在 Windows 11 上通过爱思助手导入安装，或将 `IMBridge.ipa` 传至设备后使用 Filza 直接点击安装。
- **`ideviceinstaller`**：
  ```bash
  ideviceinstaller -i dist/IMBridge.ipa
  ```

### 触发与日常使用

1. **初始状态与防误删保护**：桌面显示名为 **`IM Bridge`** 的应用图标，样式为**剪影小人持锤凿敲击绿色信息气泡**（iOS 7 圆角矩形）；长按进入桌面抖动编辑模式时，图标左上角**不显示 `×`**（禁止从桌面长按删除）。
2. **安装重启防弹窗屏蔽**：在 `imagent`（拦截 `IMDAccount` 注册错误与告警信息）与 `SpringBoard`（`SBAlertItemsController` 精准识别 iMessage / Apple ID 密码、验证码、登录与激活提示）双层自动屏蔽安装或重启后弹出的 iMessage 密码/代码提示框，绝不误伤低电量、Wi-Fi 等无关系统弹窗。
3. **点击触发激活**：
   - 点击桌面图标进行无界面触发（应用立即退出，不弹出前景窗口）；
   - 桌面图标即时切换为**气泡爆炸、小人被弹飞**的激活态；
   - 静默将激活状态置为 `1`（写入 `/var/mobile/Library/IMBridge/state`、同步 Darwin 状态并记录日志），激活本地 iMessage 账号状态（打开系统「信息」App 时跳过登录向导并允许发送），不再额外推送任何刷屏测试消息。
4. **点击关闭还原**：再次点击桌面图标，桥接切回关闭状态，桌面图标立即恢复为初始样式。
5. **`imbridge@air` 统一交互调参与 `/Applications` 反向映射**：
   - 在系统「信息」App 中统一向 **`imbridge@air`**（大小写不限，如 `imbridge@air` / `IMBridge@Air`）发送消息即可交互：
   - **查询应用映射（发送 `apps` 或 `list`）**：`imbridged` 启动时扫描 `/Applications/*.app/Info.plist`（兼容 `bplist00`）及 `zh-Hans.lproj`/`zh_CN.lproj`/`Base.lproj`/`en.lproj` 下的 `InfoPlist.strings` 本地化显示名，建立「图标名 / App 名 → Bundle ID」反向映射（如 `照片 -> com.apple.mobileslideshow`、`信息 -> com.apple.MobileSMS`），发送 `apps` 即可列出全部已扫描映射；
   - **查询当前配置（发送 `get`、`config` 或其他非 JSON 文本）**：返回当前 `/var/mobile/Library/IMBridge/banner.plist` 的完整双层格式化 JSON；
   - **热修改配置（发送 JSON，支持纯 JSON 或 ```` ```json ... ``` ```` 代码块包裹，可参考 `/var/mobile/Library/IMBridge/banner.json` 示例）**：
     ```json
     {
       "banner": {
         "top_offset_ratio": 0.9,
         "show_title": false,
         "font_size": 15.0
       },
       "apps": {
         "信息": {
           "show_title": true
         },
         "照片": {
           "font_size": 5
         }
       }
     }
     ```
     - 支持只传 `"banner"`、只传 `"apps"` 或同时传两者，局部更新对应字段而不丢失未提及字段；
     - `"apps"` 中的键名既可直接写 Bundle ID（如 `com.apple.mobileslideshow`）或 `*` 通配符，也可直接写图标名 / 应用名（如 `"照片"`、`"MobileSlideShow"`、`"信息"`），`imbridged` 会自动反向解析为真实 Bundle ID；将某字段设为 `null` 可清除该项局部覆盖（回退继承 `"banner"` 全局默认），将某 App 设为 `null` 可移除该 App 的覆盖条目；
     - `show_title` 同时兼容 `true`/`false` 与 `1`/`0`（亦兼容别名 `title`）；`top_offset_ratio` 校验范围为 `[0.0, 1.0]`，`font_size >= 0`；
     - 校验并持久化更新 `/var/mobile/Library/IMBridge/banner.plist` 后，`imbridge@air` 会立即回复 **`"收到！"`**——当该通知横幅弹出时 SpringBoard 按 `mtime` 热重载新配置，效果立即可见；若 JSON 语法或字段值非法，则回复具体错误原因及当前合法配置 JSON。

### 「信息」气泡原生 Markdown 与轻量 HTML 渲染

在 `MobileSMS` 进程内，`IMBridgeIM.dylib`（`src/imessage/richtext_core.{h,c}` + `MessageHook.m`）自动渲染气泡富文本，同时保持底层 `CKTextMessagePart` 原始文本不变，**长按消息气泡复制仍可获得干净的原始 JSON 或 Markdown**：

- **原生 Markdown 语法**：支持 `#`~`###` 标题、`**粗体**`、`*斜体*`、`` `行内代码` ``、```` ```代码块``` ````、`> 引用`、`-`/`*` 列表、`[链接](url)`（可点击）；普通纯文本与纯 JSON 保持原样不误判。
- **轻量 HTML（安全过滤）**：支持 `<b>`、`<i>`、`<strong>`、`<em>`、`<span style>`、`<a>`、`<pre>`、`<code>`、`<ul>`、`<li>`、`<br>`、`<p>`；自动剔除 `<script>`、`<iframe>`、`<object>`、`on*` 事件属性与 `javascript:` 链接，并按文本+样式做 `NSCache` 缓存避免滚动卡顿。

### 双层 `banner.plist` 通知横幅自定义与 `banner.json` 示例

- **两层继承与按 App 精准隔离**：SpringBoard 从 `BBBulletin` `sectionID` 提取当前通知所属 App Bundle ID，在 `/var/mobile/Library/IMBridge/banner.plist` 的 `"apps"` 表中大小写不敏感查找对应规则（支持 `*` 通配符），以 `"banner"` 全局默认为基底按已配置字段局部覆盖合并：
  - **命中 `"apps"` 规则的 App**：
    - **`top_offset_ratio`（`[0.0, 1.0]`，默认 `0.9`）**：按比例自动适配 iPad Air 竖屏（1024pt）与横屏（768pt），并支持向下滑动关闭与键盘避让（`usable_h = max(0, 容器高度 - 横幅高度 - 键盘高度)`，`shown_y = top_offset_ratio * usable_h`）。设为 `0.0` 时回到系统顶端原位（从 `-bannerHeight` 滑入/滑出）；`> 0.0` 时从屏幕底端滑入/滑出；
    - **完全去掉通知图标**：隐藏 `_iconImageView` 并回收左侧图标留白，使用对称水平边距；
    - **`show_title` 开关（`<false/>` / `<true/>`，默认 `<false/>`）**：`false` 时隐藏通知标题与时间标签，仅显示通知正文并自动在横幅高度内垂直居中；`true` 时保留标题与正文，仍去掉图标并应用合并后的位置与字号；
    - **`font_size`（默认 `15.0`）& 可选 `font_name`（默认 `""`）**：自定义正文字号与字体名（无效字体名自动回退系统字体）。
  - **未在 `"apps"` 中配置的 App**：完全不修改，保持 iOS 7 原生顶部弹出、原图标、原标题与原字体，互不干扰。
- **免重编译热配置**：安装 DEB 时自动初始化或升级迁移（旧版 `banner.plist` 自动备份为 `banner.plist.bak`）；若手动写入二进制 `bplist00`，`imbridged` 也会自动读入并转为标准 XML；每次展示/布局横幅前 SpringBoard 按 `mtime` 自动热重载，无需 Respring。默认 `/var/mobile/Library/IMBridge/banner.plist` 内容如下：

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>banner</key>
  <dict>
    <key>top_offset_ratio</key>
    <real>0.9</real>
    <key>show_title</key>
    <false/>
    <key>font_size</key>
    <real>15.0</real>
  </dict>
  <key>apps</key>
  <dict>
    <key>com.apple.MobileSMS</key>
    <dict>
      <key>show_title</key>
      <true/>
    </dict>
    <key>com.apple.mobileslideshow</key>
    <dict>
      <key>font_size</key>
      <real>5.0</real>
    </dict>
  </dict>
</dict>
</plist>
```

- **同级 JSON 示例文件（`/var/mobile/Library/IMBridge/banner.json`）**：安装 DEB 及启动 `imbridged` 时自动在 `/var/mobile/Library/IMBridge/banner.plist` 同级目录生成标准合法 JSON 示例文件（属主 `mobile:mobile`，权限 `0644`），可直接复制发送给 `imbridge@air` 调试：

```json
{
  "banner": {
    "top_offset_ratio": 0.9,
    "show_title": false,
    "font_size": 15.0
  },
  "apps": {
    "com.apple.MobileSMS": {
      "show_title": true
    },
    "com.apple.mobileslideshow": {
      "font_size": 5
    }
  }
}
```

---

## 本地调试接口、环境变量与日志

以下接口仅监听设备本地回环地址 `127.0.0.1`，可在 SSH 登录设备后使用 `curl` / `nc` 直接调试：

### 1. 守护进程 HTTP 接口（`127.0.0.1:8788`）

- **健康检查与当前开关状态**（`GET /health`）：
  ```bash
  curl -s http://127.0.0.1:8788/health
  # 返回示例: {"ok":true,"active":true}
  ```

- **手动触发静默激活**（`POST /trigger`）：
  ```bash
  curl -s -X POST http://127.0.0.1:8788/trigger
  # 返回示例: {"ok":true,"active":true,"triggered":true}
  ```

- **模拟 `imbridge@air` 上行修改配置 / 查询映射**（`POST /uplink`）：
  ```bash
  curl -s -X POST http://127.0.0.1:8788/uplink \
    -H 'Content-Type: application/json' \
    -d '{"recipient":"imbridge@air","text":"{\"banner\":{\"top_offset_ratio\":0.85,\"show_title\":false},\"apps\":{\"照片\":{\"font_size\":16.0}}}"}'
  # 返回示例: {"ok":true,"queued":true,"sender":"imbridge@air","text":"收到！"}
  ```

### 2. `imagent` 下行注入端口（`127.0.0.1:8789`）

`IMBridgeIM.dylib` 在 `imagent` 进程内监听 `127.0.0.1:8789`，接收单行 JSON（以 `\n` 结尾）或带 JSON Body 的 HTTP POST，直接将消息注入系统「信息」数据库与会话界面：

```bash
printf '{"sender":"imbridge@air","text":"hello from 8789"}\n' | nc 127.0.0.1 8789
```

### 3. 运行文件、环境变量与日志路径

- 运行目录：`/var/mobile/Library/IMBridge/`（所有状态与日志文件均不使用隐藏点号）
  - 守护进程日志：`/var/mobile/Library/IMBridge/imbridged.log`
  - 持久化开关状态：`/var/mobile/Library/IMBridge/state`（`1` 表示激活，`0` 表示关闭）
  - 双层横幅外观热配置（安装与启动时自动创建）：`/var/mobile/Library/IMBridge/banner.plist`（旧版升级自动备份为 `banner.plist.bak`）
  - JSON 调参示例文件（安装与启动时自动创建）：`/var/mobile/Library/IMBridge/banner.json`
  - 最新通知载荷：`/var/mobile/Library/IMBridge/notify.plist`
  - 通知中心列表缓存：`/var/mobile/Library/IMBridge/bulletins.plist`
  - 单实例锁文件：`/var/mobile/Library/IMBridge/imbridged.pid`
- 可选环境变量：
  - `IMBRIDGE_DIR`：覆盖默认运行目录（默认 `/var/mobile/Library/IMBridge`）
  - `IMBRIDGE_APPS_DIR`：覆盖 `/Applications` 扫描目录（默认 `/Applications`，主要用于本地单测）
  - `IMBRIDGE_PORT`：守护进程 HTTP 监听端口（默认 `8788`）
  - `IMBRIDGE_INJECT_PORT`：`imagent` 下行注入端口（默认 `8789`）
  - `IMBRIDGE_NOTIFY_INTERVAL_MS`：通知调度间隔毫秒数（默认 `1300`）

查看实时日志：

```bash
tail -f /var/mobile/Library/IMBridge/imbridged.log
```
