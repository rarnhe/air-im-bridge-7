# imagent-bridge（IMBridge）

面向已越狱 **iOS 7 iPad Air（`arm64`）** 的无界面 IPA 触发器（`IMBridge`）与 DEB 系统插件组合（`com.local.imbridge` / `imbridged`），提供以下核心能力：

- **iMessage 本地激活与 `IMBridge@Air` / `bot@local` 收发桥接**：在 `MobileSMS` 与 `imagent` 中按需激活本地 iMessage 账号状态、跳过 Apple ID 登录向导；内置 `IMBridge@Air` 交互账户用于在线热修改横幅配置，并兼容 `bot@local` / `imbridge` / `*@local` / `local:*` / `bot` 本地环回消息。
- **「信息」气泡原生 Markdown 与轻量 HTML 渲染**：在 `MobileSMS` 中支持常见 Markdown 与安全过滤后的轻量 HTML 富文本渲染，同时保留底层原始文本，长按复制仍可直接获取干净的原始 JSON 或 Markdown。
- **按 App 作用域过滤的底部通知横幅与顺序播报**：由 `imbridged` 与 `IMBridgeBulletin.bundle` 依次推送 `"hello"` → `"你"` → `"成功"`，并在 SpringBoard 中仅对匹配 `banner.plist` `app_name`（默认 `com.apple.MobileSMS`）的通知启用底部位置、自定义字体/字号、交替双态图标及下滑关闭，其他 App 通知保持系统原生样式。
- **无界面触发与双态 iOS 7 桌面图标切换**：点击桌面图标即触发无界面开关与状态同步，在**剪影小人持锤凿敲击绿色信息气泡**（关闭态）与**气泡爆炸、小人被弹飞**（激活态）两套 iOS 7 圆角矩形图标之间即时切换。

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
│   ├── test_message_core.c                     # iMessage 激活状态机与收发编解码单测
│   ├── test_richtext_core.c                    # Markdown 解析与轻量 HTML 安全过滤单测
│   ├── test_banner_core.c                      # 底部横幅布局、app_name 过滤、旋转、键盘避让、下滑关闭单测
│   ├── test_daemon_core.c                      # 守护进程 HTTP 路由、banner.plist 读写、IMBridge@Air、单实例锁单测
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
    └── springboard/                            # SpringBoard 底部横幅与双态图标插件（IMBridgeSpringBoard.dylib + IMBridgeSpringBoard.plist）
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
| `npm test` | `make test` | **Track 1**：在 Windows 11 上先于宿主机原生运行 `tests/test_repo_conventions.ts`，随后自动探测 WSL2 编译运行全部 C 核心单测（`test_message_core`、`test_banner_core`、`test_daemon_core`）；在 Linux/macOS 上直接执行 `make -C tests test`（支持 `CC=clang`）。 |
| `npm run test:conventions` | — | 仅在当前宿主机运行规范、扁平目录、`Info.plist` 与 10 张双态 PNG 图标校验（也可执行 `node tests/run-tests.ts --conventions-only`，无需 WSL）。 |
| `npm run build:ios7`（或 `npm run build`） | `make build` | **Track 2**：通过 `node scripts/build-ios7.ts` 自举检测并调用沙盒外置构建（`TARGET=iphone:clang:11.4:7.0`，`ARCHS=arm64`），生成 `dist/IMBridge.ipa`、`dist/com.local.imbridge_1.0.0_iphoneos-arm.deb` 并拷贝 `dist/install-ipa-deb.ts`，不污染 `src/`。 |
| `npm run verify:packages` | — | 运行 `node scripts/verify-packages.ts`，纯 Node 解析 `dist/IMBridge.ipa` 并校验 `dist/com.local.imbridge_1.0.0_iphoneos-arm.deb`（Windows 下自动通过 WSL `dpkg-deb`），验证 5 个 `arm64` Mach-O 二进制与 `minOS=7.0`、`Info.plist`、10 张双态图标尺寸、DEB `DEBIAN/{control,postinst,prerm}` 权限与旧版清理逻辑、`dist/install-ipa-deb.ts` 以及 `src/` 扁平无污染状态。 |
| `npm run verify` | `make verify` | 一键顺序执行 Track 1 测试 + Track 2 编译打包 + `verify-packages.ts` 全量校验。 |
| `npm run install:ios7` | — | 运行 `node scripts/install-ipa-deb.ts`，通过 USB（`libimobiledevice 1.2.1` + `iproxy 49227 -> 22` + OpenSSH stdin 流式传包）一键安装 `dist/` 中的 IPA 与 DEB 并校验 `com.local.imbridged` 已加载。 |
| `npm run clean` | `make clean` | 清理 `dist/` 与测试临时目录。 |

### 构建产物（`dist/`）

执行 `npm run build:ios7` 或 `npm run verify` 后，在 `dist/` 目录下扁平生成 3 个文件：

1. `dist/IMBridge.ipa`
   - Bundle ID：`com.local.imbridge`（可执行名 `IMBridge`，桌面显示名：`信息激活`，`MinimumOSVersion=7.0`，`UIApplicationExitsOnSuspend=true`）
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
  - 初始化 `/var/mobile/Library/IMBridge/state` 与默认 `/var/mobile/Library/IMBridge/banner.plist`（若不存在则自动创建，首项为 `app_name = com.apple.MobileSMS`，权限 `0644`，属主 `mobile:mobile`），并修正 `root:wheel` 属主和权限；
  - 通过 `launchctl load -w` 加载 `/Library/LaunchDaemons/com.local.imbridged.plist`（服务标签 `com.local.imbridged`，开机自启并保活），并自动重载 `imagent`、`MobileSMS` 与 `SpringBoard`。
- 如需卸载，执行：
  ```bash
  dpkg -r com.local.imbridge
  killall -9 SpringBoard imagent MobileSMS
  ```

#### 2. 手动安装无界面 IPA 触发器

> 提示：如曾安装旧版 IPA（Bundle ID `com.local.imagentbridge`），请先执行 `ideviceinstaller -U com.local.imagentbridge`，或在桌面长按删除旧的「信息激活」图标，否则桌面会出现两个图标。

任选以下方式之一安装 `dist/IMBridge.ipa`：

- **AppSync Unified + 爱思助手 / Filza**：在 Windows 11 上通过爱思助手导入安装，或将 `IMBridge.ipa` 传至设备后使用 Filza 直接点击安装。
- **`ideviceinstaller`**：
  ```bash
  ideviceinstaller -i dist/IMBridge.ipa
  ```

### 触发与日常使用

1. **初始状态**：桌面显示名为「信息激活」的应用图标，样式为**剪影小人持锤凿敲击绿色信息气泡**（iOS 7 圆角矩形）。
2. **点击触发激活**：
   - 点击桌面图标进行无界面触发（应用立即退出，不弹出前景窗口）；
   - 桌面图标即时切换为**气泡爆炸、小人被弹飞**的激活态；
   - 激活本地 iMessage 账号状态（打开系统「信息」App 时跳过登录向导并允许发送）；
   - 屏幕底端依次弹出三条通知横幅：`"hello"` → `"你"` → `"成功"`（默认间隔 1300 ms；通知图标按条严格交替显示点击前与点击后双态图标；支持横竖屏实时重排、向下滑动关闭，以及弹出键盘时自动上移避让）；
   - 序列播报结束后，`imbridged` 会额外通过 **`IMBridge@Air`** 向「信息」发送一条当前 `banner.plist` 的格式化 JSON，方便直接复制调参。
3. **点击关闭还原**：再次点击桌面图标，桥接切回关闭状态，桌面图标立即恢复为初始样式。
4. **`IMBridge@Air` 在线交互调参**：
   - 在系统「信息」App 中打开 **`IMBridge@Air`** 对话，长按复制收到的 JSON，修改任意字段（支持部分字段更新，支持纯 JSON 或 ```` ```json ... ``` ```` 代码块包裹）后直接发送回 **`IMBridge@Air`**；
   - `imbridged` 校验并原子更新 `/var/mobile/Library/IMBridge/banner.plist`（`app_name` 始终置顶），随后回复 **`"收到！"`**——该通知弹出时 SpringBoard 按 `mtime` 热重载新配置，效果立即可见；
   - 发送非 JSON 文本（如 `get` 或 `config`）会返回当前格式化 JSON；若 JSON 语法或字段值非法，会回复具体错误原因及当前合法 JSON。
5. **`bot@local` / `imbridge` 本地消息桥接**：在激活状态下，于系统「信息」App 中向 `bot@local` 或 `imbridge` 发送任意文本，插件会将其转发至守护进程 `imbridged` 并在短时间内自动回注 `"收到: <原文>"` 作为下行消息。

### 「信息」气泡原生 Markdown 与轻量 HTML 渲染

在 `MobileSMS` 进程内，`IMBridgeIM.dylib`（`src/imessage/richtext_core.{h,c}` + `MessageHook.m`）自动渲染气泡富文本，同时保持底层 `CKTextMessagePart` 原始文本不变，**长按消息气泡复制仍可获得干净的原始 JSON 或 Markdown**：

- **原生 Markdown 语法**：支持 `#`~`###` 标题、`**粗体**`、`*斜体*`、`` `行内代码` ``、```` ```代码块``` ````、`> 引用`、`-`/`*` 列表、`[链接](url)`（可点击）；普通纯文本与纯 JSON 保持原样不误判。
- **轻量 HTML（安全过滤）**：支持 `<b>`、`<i>`、`<strong>`、`<em>`、`<span style>`、`<a>`、`<pre>`、`<code>`、`<ul>`、`<li>`、`<br>`、`<p>`；自动剔除 `<script>`、`<iframe>`、`<object>`、`on*` 事件属性与 `javascript:` 链接，并按文本+样式做 `NSCache` 缓存避免滚动卡顿。

### 通知横幅自定义（`app_name` 过滤、顶部距离、字体/字号与交替图标）

- **按 `app_name` 精确过滤作用范围**：SpringBoard 从当前通知所属的 `BBBulletin` `sectionID` 提取 App Bundle ID，**仅当匹配 `app_name` 时**才启用底部 `top_offset` 位置与动画、自定义字体/字号、交替双态图标及下滑关闭；其他 App 通知完全保持系统默认（顶部正常弹出、原字体、原图标），互不干扰。支持单个 Bundle ID（默认 `com.apple.MobileSMS`）、逗号分隔多个 Bundle ID，或留空/`"*"` 匹配全部通知。
- **交替通知图标**：每条匹配的新通知自动从 `IMBridge.app` 加载小尺寸圆角图标，按条严格在**点击前图标**（`Icon-Small-40@2x.png` 等）与**点击后图标**（`Icon-On-Small-40@2x.png` 等）之间交替显示；同一条通知内的多次重排不会重复翻转。
- **编译期默认常量**（位于 `src/springboard/banner_core.h`）：
  - `IMB_BANNER_DEFAULT_APP_NAME`（默认 `"com.apple.MobileSMS"`）：横幅自定义生效的目标 App Bundle ID。
  - `IMB_BANNER_DEFAULT_TOP_OFFSET`（默认 `900.0`）：横幅距屏幕顶端的距离。设为 `0.0` 时回到系统顶端原位置（从 `-bannerHeight` 滑入/滑出）；`> 0` 时向底端移动并自动夹紧至 `[0, 容器高度 - 横幅高度 - 键盘高度]`（从屏幕底端滑入/滑出）。
  - `IMB_BANNER_DEFAULT_FONT_NAME`（默认 `""`）：自定义字体名称（空字符串表示系统默认字体，可设为 `HelveticaNeue`、`STHeitiSC-Medium`、`CourierNewPS-BoldMT` 等；若字体名不存在则自动回退系统字体）。
  - `IMB_BANNER_DEFAULT_TITLE_FONT_SIZE`（默认 `16.0`）：通知标题字号（`<= 0` 表示沿用系统默认）。
  - `IMB_BANNER_DEFAULT_FONT_SIZE`（默认 `15.0`）：通知正文字号（`<= 0` 表示沿用系统默认）。
- **免重编译热配置（`/var/mobile/Library/IMBridge/banner.plist`）**：安装 DEB 或启动 `imbridged` 时若不存在会自动创建默认文件（`app_name` 置顶）。可通过「信息」给 **`IMBridge@Air`** 发 JSON 修改，或直接编辑该文件；SpringBoard 每次展示/布局横幅前按 `mtime` 自动热重载，无需重编译或 Respring。默认内容如下：

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>app_name</key>
	<string>com.apple.MobileSMS</string>
	<key>top_offset</key>
	<real>900.0</real>
	<key>font_name</key>
	<string></string>
	<key>title_font_size</key>
	<real>16.0</real>
	<key>font_size</key>
	<real>15.0</real>
</dict>
</plist>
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

- **手动触发激活与顺序通知播报**（`POST /trigger`）：
  ```bash
  curl -s -X POST http://127.0.0.1:8788/trigger
  # 返回示例: {"ok":true,"active":true,"triggered":true,"sequence":["hello","你","成功"]}
  ```

- **模拟上行消息并触发 `bot@local` / `imbridge` 自动回复**（`POST /uplink`）：
  ```bash
  curl -s -X POST http://127.0.0.1:8788/uplink \
    -H 'Content-Type: application/json' \
    -d '{"recipient":"bot@local","text":"测试消息"}'
  # 返回示例: {"ok":true,"queued":true,"sender":"bot@local","text":"收到: 测试消息"}
  ```

### 2. `imagent` 下行注入端口（`127.0.0.1:8789`）

`IMBridgeIM.dylib` 在 `imagent` 进程内监听 `127.0.0.1:8789`，接收单行 JSON（以 `\n` 结尾）或带 JSON Body 的 HTTP POST，直接将消息注入系统「信息」数据库与会话界面：

```bash
printf '{"sender":"bot@local","text":"hello from 8789"}\n' | nc 127.0.0.1 8789
```

### 3. 运行文件、环境变量与日志路径

- 运行目录：`/var/mobile/Library/IMBridge/`（所有状态与日志文件均不使用隐藏点号）
  - 守护进程日志：`/var/mobile/Library/IMBridge/imbridged.log`
  - 持久化开关状态：`/var/mobile/Library/IMBridge/state`（`1` 表示激活，`0` 表示关闭）
  - 横幅外观热配置（安装与启动时自动创建，默认 `app_name = com.apple.MobileSMS`）：`/var/mobile/Library/IMBridge/banner.plist`
  - 最新通知载荷：`/var/mobile/Library/IMBridge/notify.plist`
  - 通知中心列表缓存：`/var/mobile/Library/IMBridge/bulletins.plist`
  - 单实例锁文件：`/var/mobile/Library/IMBridge/imbridged.pid`
- 可选环境变量：
  - `IMBRIDGE_DIR`：覆盖默认运行目录（默认 `/var/mobile/Library/IMBridge`）
  - `IMBRIDGE_PORT`：守护进程 HTTP 监听端口（默认 `8788`）
  - `IMBRIDGE_INJECT_PORT`：`imagent` 下行注入端口（默认 `8789`）
  - `IMBRIDGE_NOTIFY_INTERVAL_MS`：顺序通知间隔毫秒数（默认 `1300`）

查看实时日志：

```bash
tail -f /var/mobile/Library/IMBridge/imbridged.log
```
