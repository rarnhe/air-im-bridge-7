# AirImessage7 配置会话验证

[PR #2 的最新双轨结果](https://github.com/rarnhe/air-imessage-7/pull/2/checks)按提交记录。以下区分本地执行结果、CI 检查范围和真机验证。

## 本地通过

- Node 24 与 GCC 运行 `make -C tests test CC=gcc`，覆盖登录状态、离线发送、真实账号普通发送、账号精确匹配、群聊隔离、旧账号拒绝和富文本。
- `tests/test_config.mjs` 直接执行守护进程使用的 ES5 规则，验证文字及 apps 查询、两种完整配置回传、合并、密钥保留、错误字段、类型、非法 JSON 与跨账号拒绝。
- 使用 AirBanner7 的 454a7a0 与 AirVoice7 的 bd88bad 安装脚本中默认 JSON，验证读取及写入内容往返。
- 仓库结构、图标、plist 和原生输入接口引用检查通过。

## GitHub Actions

| 轨道 | 验收项目 |
| --- | --- |
| Ubuntu 和 Windows | GCC、Clang、ASan、UBSan、Node 配置测试、TypeScript 和宿主检查 |
| iOS 7 arm64 | Theos 构建、Mach-O 和权限、IPA 及 DEB 结构、检查同一插件的三个注入目标、图标和 ChatKit 符号，排除独立 SpringBoard 插件、BulletinBoard 包及旧 banner.json 初始化 |

## 静音开关与输入提示回归

- 本地 `npm test` 通过。输入状态测试覆盖同会话多入口合并、旧定时器失效、取消、后备图层撤回及 1500 种时长。配置隔离、富文本、无 Node 嵌入及项目检查通过。
- CI 解包验证 IPA 不含 UIApplicationMain，单个 Tweak 的过滤配置包含 SpringBoard、MobileSMS、imagent。检查图标和原生输入图层符号，并排除旧横幅控制器。
- 自动测试无法证明设备上的私有方法签名、触摸事件、缓存刷新及动画绘制效果。以本页顶部链接中的最新提交检查为准。

## 待 iOS 7 真机复核

- 连续点击桌面图标两次，间隔超过 250 毫秒，检查无启动动画、声音或角标变化。核对开关图标、state 文件、重启桌面后的恢复与其他图标的正常启动。
- 观察输入提示在键盘收放、横竖屏切换时的位置，核对原生 Cell 或 Layer 日志、撤回原因及回复等待结果。


1. 未登录打开信息，连续向普通联系人发送三条文字，确认单个原生提示消失，两个配置会话均无回复。
2. 发送后切换会话或收到真实消息，检查旧提示撤回且不影响新会话。
3. 分别向两个配置账号发送文字，核对原文件内容（用测试密钥）。交错发送有效更新与查询，确认撤回之后才回复，文件权限及未修改字段保持可用。
4. 发送另一账号的 JSON、错误类型与损坏的 JSON，核对两文件均未改变。检查文件缺失、拒绝写入时不回复成功。
5. 检查设备上的 Unix 套接字权限、守护进程状态、原生输入显示和两应用重新加载。交叉编译不覆盖这些运行时行为。

## 清单同步与 WSL 构建回归

- 在没有 Node 的 Bash 路径下复现旧构建脚本第 170 行失败。修复后运行 `npm test` 通过，嵌入阶段只提供 od 和 awk。测试编译生成的数组，检查末尾零字节，并将原始配置、中文和 CRLF 样本逐字节比对。
- 宿主机按清单同步原生头文件、Make 变量、应用 plist、DEB 控制信息、启动配置和 USB 安装常量。测试以只读模式检查同步结果。
- CI 交叉编译阶段将 Bash 内的 node 调用设为返回 127，宿主仍以 Node 24 启动。产物检查读取实际 IPA 的显示名、版本和标识，验证 DEB 中清单指定的插件、过滤条件和守护进程，拒绝旧插件残留。
- [当前提交的检查结果](https://github.com/rarnhe/air-imessage-7/pull/2/checks)包含 Windows 宿主与 Linux Theos 两种环境。未在用户的 Windows + WSL 组合或 iOS 7 真机执行。

## 发送后立即撤回的回归

真机原日志中两个会话各命中五个发送入口，随后在同一秒出现 cancelled，未出现 typing support。旧日志没有标识具体分支，无法确定实际触发源。

- 本地 npm test 通过。使用日志中的两种会话模拟五个发送入口，分别验证同 GUID 回显、本人消息、空回执、未知方向、输入状态和其他会话不会被判为对方正文。验证真正来信、同会话重建和不同会话的区分。
- 真机预期在 typing: waiting 750ms 后看到 native cell visible 或 native layer attached，随后 typing end: completed。提前结束时记录原因、阶段和耗时。未直接运行 iOS 7 的 ChatKit，测试不代表屏幕上已观察到动画。
