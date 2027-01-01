# AirImessage7

越狱 iOS 7 arm64 的本地信息工具。安装 IPA 和 DEB 后，点击桌面图标切换开关。保留未登录时使用「信息」的本地会话、发送回执和富文本显示。未登录时的本地已送达标记不代表 Apple 服务器已投递。

## 配置会话

先安装对应应用并确认其配置文件存在。新建单人会话，收件人使用下表地址。

| 收件人 | 目标文件 | 可发送的局部修改 |
| --- | --- | --- |
| `config@airbanner7` | `/var/mobile/Library/AirBanner7/config.json` | `{"banner":{"show_title":false}}` |
| `config@airvoice7` | `/var/mobile/Library/AirVoice7/config.json` | `{"timeoutMs":12000}` |

- 发送普通文字（包括 `apps`）可查看当前 JSON。密钥原样显示在聊天记录中，分享截图和备份时请注意。
- 发送 JSON 对象时，按目标应用校验字段和类型，递归合并，数组整体替换。空的嵌套对象可清空对应分组。成功落盘后回复“收到！”。格式错误、文件缺失或保存失败时返回提示。
- AirBanner7 支持 `banner` 和最多 32 个 `apps` 覆盖项。位置比例 0 到 1，字号非负。AirVoice7 支持 ASR、LLM 的 URL、密钥和模型名、唤醒词数组和 1 到 15000 毫秒的整数超时。
- 其他联系人不访问配置，不收到自动文字回复。已登录时普通消息沿用原有发送流程。群聊不参与配置。
- MobileSMS 同时监听 CKTranscriptController、CKConversation 和 IMChat 发送入口。优先使用当前会话的原生输入状态。若没有可用的输入消息或没有显示原生气泡，则在当前会话输入栏上方挂载 ChatKit 的 CKTypingIndicatorLayer。连续发送共享提示，来信、切换会话或关闭开关时撤回。该提示是本机模拟，不能据此判断对方是否真的在输入。
- 配置服务以 mobile 运行，通过本地 Unix 套接字按顺序处理请求。收到撤回通知后处理配置。若系统没有提供一致的消息 GUID 或进程退出，最多等待 6 秒。普通账号不生成自动回复。

## 桌面开关与真机排查

更新时请同时安装 IPA 和 DEB，并确保 SpringBoard 已重新加载。单个插件按进程分工，SpringBoard 只负责拦截本应用启动和刷新图标。IPA 备用入口只发送通知，不创建窗口、播放声音或更改角标。守护进程是开关状态的唯一写入者，保存成功才通知刷新。没有横幅定制或 BulletinBoard 插件。

日志文件为 `/var/mobile/Library/AirImessage7/airimessage7d.log`。检查 `hook` 的方法签名与安装结果，点击图标后检查 `icon tap blocked` 与 `icon loaded`。发送消息后检查 `typing send`、`typing support`、`native cell visible` 或 `native layer attached`，再检查 `typing end`。配置回复若记录 `typing timeout`，说明没有及时收到撤回通知。图层挂载日志不能代替真机视觉检查。

## 构建配置

`app.manifest.json` 管理应用、插件和守护进程标识。修改后运行 `npm run sync:manifest` 可同步清单，`npm run build:ios7` 也会在宿主机自动同步。请将同步生成的文件与清单一起提交。修改插件名称时同步重命名过滤 plist。

Windows 下在 PowerShell 中运行 `npm run build:ios7`。Node.js 只需装在 Windows 端，WSL 使用 `od` 和 `awk` 嵌入配置脚本，无需另装 Node.js。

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
| `npm test` | `make test` | **Track 1**：在 Windows 11 上先于宿主机原生运行 `tests/test_repo_conventions.ts`，随后自动探测 WSL2 编译运行全部 C 核心单测（`test_message_core`、`test_richtext_core`）；在 Linux/macOS 上直接执行 `make -C tests test`（支持 `CC=clang`）。 |
| `npm run test:conventions` | — | 仅在当前宿主机运行规范、扁平目录、`Info.plist` 与 10 张双态 PNG 图标校验（也可执行 `node tests/run-tests.ts --conventions-only`，无需 WSL）。 |
| `npm run build:ios7`（或 `npm run build`） | `make build` | **Track 2**：通过 `node scripts/build-ios7.ts` 自举检测并调用沙盒外置构建（`TARGET=iphone:clang:11.4:7.0`，`ARCHS=arm64`），生成 `dist/AirImessage7.ipa`、`dist/com.local.airimessage7_1.0.0_iphoneos-arm.deb` 并拷贝 `dist/install-ipa-deb.ts`，不污染 `src/`。 |
| `npm run verify` | `make verify` | 一键顺序执行 Track 1 测试 + Track 2 编译打包 + `verify-packages.ts` 全量校验。 |
| `npm run install:ios7` | — | 运行 `node scripts/install-ipa-deb.ts`，通过 USB（`libimobiledevice 1.2.1` + `iproxy 49227 -> 22` + OpenSSH stdin 流式传包）一键安装 `dist/` 中的 IPA 与 DEB 并校验 `com.airimessage7.daemon` 已加载。 |
| `npm run clean` | `make clean` | 清理 `dist/` 与测试临时目录。 |

### 构建产物（`dist/`）

执行 `npm run build:ios7` 或 `npm run verify` 后，在 `dist/` 目录下扁平生成 4 个文件：

1. `dist/AirImessage7.ipa`
   - Bundle ID：`com.local.airimessage7`（可执行名 `AirImessage7`，桌面显示名 `Air iMessage`，`MinimumOSVersion=7.0`，`UIApplicationExitsOnSuspend=true`）
   - 内含 `Payload/AirImessage7.app/AirImessage7`（`arm64` 可执行文件）、`Info.plist` 及 10 张双态图标 PNG。
2. `dist/com.local.airimessage7_1.0.0_iphoneos-arm.deb`
   - 包名：`com.local.airimessage7`（版本 `1.0.0`，架构 `iphoneos-arm`，依赖 `mobilesubstrate`，含 `Conflicts: com.local.imagentbridge` / `Replaces: com.local.imagentbridge` 实现旧版平滑替换）
   - 安装内容：
     - `/Library/MobileSubstrate/DynamicLibraries/AirImessage7.{dylib,plist}`
     - `/usr/local/bin/airimessage7d`（内嵌 Bundle ID：`com.airimessage7.daemon`）
     - `/Library/LaunchDaemons/com.airimessage7.daemon.plist`（Label：`com.airimessage7.daemon`）
3. `dist/install-ipa-deb.ts`
   - 与安装包同目录分发的零依赖一键安装脚本，下载 CI Artifact 解压后可直接运行 `node install-ipa-deb.ts`。
4. `dist/uninstall-ipa-deb.ts` 支持 `both`、`ipa`、`deb`，默认保留配置。

### 通过 GitHub Actions 双轨 CI 自动构建与下载

仓库已配置 `.github/workflows/test.yml`（`Dual-Track Verification & iOS 7 arm64 Build`，Node.js 24），在推送到 `main` / `feat/**`、创建或更新 Pull Request、或手动触发 `workflow_dispatch` 时自动运行：

- **Track 1: Unit & Architecture Tests (Ubuntu)**：执行目录与隔离检查、GCC / Clang 双编译器单测、ASan + UBSan 内存检查、`node tests/test_repo_conventions.ts` 以及 TypeScript 类型检查；
- **Track 1: Windows 11 Host Tooling & Typecheck (Windows)**：在 `windows-latest` 上验证 `node tests/run-tests.ts --conventions-only`、`node tests/test_repo_conventions.ts` 与 TypeScript 类型检查；
- **Track 2: iOS 7 arm64 Theos IPA + DEB Build (Ubuntu)**：自动缓存并装配 Theos + `iOSToolchain-x86_64` + `iPhoneOS11.4.sdk`，运行 `node scripts/build-ios7.ts`、`node scripts/verify-packages.ts` 与 `otool -hv`，并上传 Workflow Artifact **`airimessage7-ios7-arm64-packages`**（内含 `AirImessage7.ipa`、`com.local.airimessage7_1.0.0_iphoneos-arm.deb` 、`install-ipa-deb.ts` 与 `uninstall-ipa-deb.ts`，解压后位于同一目录），可直接从 Actions 页面下载安装。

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
  - `deb` / `both` 模式：拉起 `iproxy 49227 22 <id>` 建立 USB 隧道，通过 `ssh -T -p 49227 -o HostKeyAlgorithms=+ssh-rsa -o HostKeyAlias=ipad-<id> -o ConnectTimeout=10 root@127.0.0.1`（兼容 iOS 7 OpenSSH RSA 算法，仅需输入一次 `root` 密码）将 `.deb` 经 stdin 流式写入设备临时文件，自动执行 `export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"`、`dpkg -i`、`dpkg-query` 安装状态核验（`com.local.airimessage7`）及 `launchctl list | grep -F com.airimessage7.daemon`。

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
- `both`（默认）：同时安装 `AirImessage7.ipa` 与 `com.local.airimessage7_1.0.0_iphoneos-arm.deb`
- `ipa`：仅安装 `AirImessage7.ipa`
- `deb`：仅安装 `com.local.airimessage7_1.0.0_iphoneos-arm.deb`
- `-h` / `--help`：显示帮助信息

### 输入提示提前结束时

在日志中查找 `typing: waiting 750ms`。同一条消息被五个发送入口捕获时只启动一次。本人回显及状态回调会记录 `ignored callback`。若出现 `typing end`，请查看原因及毫秒耗时，`peer content` 表示对方来信，`chat changed` 表示切换会话，`transcript hidden` 表示聊天页不可见，`completed` 表示提示周期正常结束。单独的 `reply: typing ended` 仅表示配置服务收到结束通知。
