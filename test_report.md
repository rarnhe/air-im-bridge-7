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
| iOS 7 arm64 | Theos 构建、Mach-O 和权限、IPA 及 DEB 结构、确认没有 SpringBoard 插件、BulletinBoard 包和旧 banner.json 初始化 |

## 待 iOS 7 真机复核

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
