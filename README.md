# imagent-bridge

面向已越狱 **iOS 7 iPad Air（`arm64`）** 的无界面 IPA 触发器与 DEB 系统插件组合，提供以下核心能力：

- **iMessage 本地激活与 `bot@local` 收发桥接**：在 `MobileSMS` 与 `imagent` 中按需激活本地 iMessage 账号状态、跳过 Apple ID 登录向导，并将发往 `bot@local` 的消息经由本地守护进程环回注入为下行消息。
- **底部通知横幅与顺序播报**：由后台守护进程与 `BulletinBoard` 插件依次推送 `"hello"` → `"你"` → `"成功"`，并在 SpringBoard 中将横幅劫持至屏幕底部呈现（支持横竖屏自适应、向下滑手势关闭、软键盘自动避让）。
- **无界面触发与双态 iOS 7 桌面图标切换**：点击桌面图标即触发无界面开关与状态同步，在**剪影小人持锤凿敲击绿色信息气泡**（关闭态）与**气泡爆炸、小人被弹飞**（激活态）两套 iOS 7 圆角矩形图标之间即时切换。

---

## 目录结构

源码目录 `src/` 保持严格扁平结构（仅包含一层功能子目录），构建时由外置沙盒脚本复制编译，不污染工作区：

```text
.
├── Makefile                                    # 顶层统一入口（test / build / verify / clean）
├── scripts/
│   ├── build.sh                                # 外置沙盒编译并打包 .ipa 与 .deb
│   └── verify_packages.py                      # Track 2 产物校验（arm64 Mach-O、minOS 7.0、plist、图标）
├── tests/
│   ├── Makefile                                # Track 1 主机端 C 单元测试与规范回归入口
│   ├── test_message_core.c                     # iMessage 激活状态机与收发编解码单测
│   ├── test_banner_core.c                      # 底部横幅布局、旋转、键盘避让、下滑关闭单测
│   ├── test_daemon_core.c                      # 守护进程 HTTP 路由、顺序播报、单实例锁单测
│   └── test_repo_conventions.py                # 扁平目录、plist 与跨模块协议一致性校验
├── .github/workflows/test.yml                  # GitHub Actions 双轨 CI 与产物自动打包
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

### 1. 主机依赖安装

#### Linux（Ubuntu / Debian）

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential clang ca-certificates curl dpkg fakeroot git \
  make perl python3 unzip xz-utils zip zstd
```

#### macOS

确保已安装 Xcode Command Line Tools，并通过 Homebrew 安装打包所需工具：

```bash
xcode-select --install
brew install dpkg fakeroot ldid xz
```

### 2. 安装 Theos、交叉编译工具链与 iOS SDK

#### Linux（`x86_64` 交叉编译 iOS 7 `arm64`）

以下命令可直接复制执行，在 `~/theos` 下安装 Theos、Linux `iOSToolchain-x86_64` 与 `iPhoneOS11.4.sdk`：

```bash
export THEOS="${HOME}/theos"
rm -rf "${THEOS}"
git clone --recursive https://github.com/theos/theos.git "${THEOS}"
mkdir -p "${THEOS}/toolchain" "${THEOS}/sdks"

curl -fsSL https://github.com/L1ghtmann/llvm-project/releases/latest/download/iOSToolchain-x86_64.tar.xz \
  -o /tmp/iOSToolchain-x86_64.tar.xz
tar -xJf /tmp/iOSToolchain-x86_64.tar.xz -C "${THEOS}/toolchain"
rm -f /tmp/iOSToolchain-x86_64.tar.xz

git clone --depth 1 https://github.com/theos/sdks.git /tmp/theos-sdks
mv /tmp/theos-sdks/iPhoneOS11.4.sdk /tmp/theos-sdks/iPhoneOS10.3.sdk "${THEOS}/sdks/"
rm -rf /tmp/theos-sdks
```

将 `THEOS` 环境变量写入 shell 配置（如 `~/.bashrc` 或 `~/.zshrc`）：

```bash
echo 'export THEOS="${HOME}/theos"' >> ~/.bashrc
source ~/.bashrc
```

#### macOS

在 macOS 上可使用系统自带 Xcode 工具链，仅需克隆 Theos 与 `iPhoneOS11.4.sdk`：

```bash
export THEOS="${HOME}/theos"
git clone --recursive https://github.com/theos/theos.git "${THEOS}"
mkdir -p "${THEOS}/sdks"
git clone --depth 1 https://github.com/theos/sdks.git /tmp/theos-sdks
mv /tmp/theos-sdks/iPhoneOS11.4.sdk "${THEOS}/sdks/"
rm -rf /tmp/theos-sdks
echo 'export THEOS="${HOME}/theos"' >> ~/.zshrc
source ~/.zshrc
```

> 说明：`scripts/build.sh` 默认会依次检测 `$THEOS`、`~/theos` 和 `/opt/theos`。

---

## 编译与双轨验证

### 本地命令

| 命令 | 说明 |
| :--- | :--- |
| `make test` | **Track 1**：在主机端使用 GCC（可通过 `make -C tests test CC=clang` 切换 Clang）编译并运行全部 C 核心单元测试（`message_core`、`banner_core`、`daemon_core`）及 `test_repo_conventions.py` 规范回归测试。 |
| `make build`（或 `bash scripts/build.sh`） | **Track 2**：将 `src/` 复制到 `/tmp/imagent-build.XXXXXX` 外置沙盒中调用 Theos（`TARGET=iphone:clang:11.4:7.0`，`ARCHS=arm64`）编译，输出 `packages/ImagentBridge.ipa` 与 `packages/com.local.imagentbridge_1.0.0_iphoneos-arm.deb`，不会在 `src/` 下产生 `.theos/` 或 `obj/`。 |
| `make verify` | 一键顺序执行 `make test`（Track 1）、`make build`（Track 2）及 `python3 scripts/verify_packages.py`，全面校验 5 个 `arm64` Mach-O 二进制格式与 `minOS=7.0`、`Info.plist`、10 张双态图标尺寸、DEB 控制信息与 `src/` 扁平无污染状态。 |
| `make clean` | 清理 `tests` 临时测试二进制、`/tmp/imagent-build.*` 与 `packages/` 目录。 |

### 构建产物

执行 `make build` 或 `make verify` 后，在 `packages/` 目录下生成两个目标包：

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

### 通过 GitHub Actions 自动构建与下载

仓库已配置 `.github/workflows/test.yml`（`Dual-Track Verification & iOS 7 arm64 Build`），在推送到 `main` / `feat/**`、创建或更新 Pull Request、或手动触发 `workflow_dispatch` 时自动运行：

- **Track 1: Unit & Architecture Tests**：执行目录/隔离检查、GCC & Clang 双编译器单测、ASan + UBSan 内存检查以及图标尺寸校验；
- **Track 2: iOS 7 arm64 Theos IPA + DEB Build**：自动搭建 Theos + `iOSToolchain-x86_64` + `iPhoneOS11.4.sdk`，执行构建与 `verify_packages.py` + `otool -hv` 校验，并上传 Workflow Artifact **`imagent-bridge-ios7-arm64-packages`**（内含 `ImagentBridge.ipa` 与 `com.local.imagentbridge_1.0.0_iphoneos-arm.deb`），可直接从 Actions 页面下载安装。

---

## 真机安装与使用方法（已越狱 iOS 7 iPad Air）

> 前置条件：设备为已越狱的 iOS 7.x `arm64` 设备（如 iPad Air），已安装 **Cydia Substrate（MobileSubstrate）**；安装未签名 IPA 时需安装 **AppSync Unified**。

### 1. 安装 DEB 插件包

将 `packages/com.local.imagentbridge_1.0.0_iphoneos-arm.deb` 拷贝到设备（例如通过 `scp` 传至 `/tmp/`）：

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

- **AppSync Unified + Filza / 爱思助手**：将 `ImagentBridge.ipa` 传至设备后使用 Filza 直接点击安装，或通过爱思助手等工具导入安装。
- **`ideviceinstaller`（macOS / Linux）**：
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
