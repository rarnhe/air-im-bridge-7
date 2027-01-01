# AirImessage7 测试报告

2027-01-01，Linux，Node.js 24.24.0。基线为 main 的 4de756c。

| 项目 | 结果 | 验证内容 |
| --- | --- | --- |
| node tests/run-tests.ts | 通过 | 消息、富文本、横幅、守护进程四组 C 测试及仓库规范 |
| 资源与清单 | 通过 | 根目录 10 张 PNG、Info.plist、应用与 launchd 标识一致，src 下无 Resources |
| bash -n scripts/build.sh | 通过 | 构建脚本语法 |
| 模拟 USB 安装与卸载 | 通过 | 使用 PATH 下的替身工具和临时目录，检查安装命令、卸载 both / ipa / deb、无安装包卸载、SSH 远端命令语法与目标包名 |
| 模拟失败 | 通过 | 非法参数、SSH 非零退出、ideviceinstaller 非零退出均返回失败，SSH 失败后不继续删除 IPA |

首轮 [Theos 打包与产物校验](https://github.com/rarnhe/air-imessage-7/actions/runs/53099414883/job/164428778368) 通过。首轮类型检查发现安装日志访问了作用域外的 sshBin，已修复并重新模拟安装与卸载。最终 Ubuntu、Windows 和 Theos 结果见 [PR 检查](https://github.com/rarnhe/air-imessage-7/pull/2/checks)。

未连接 iOS 7 真机。模拟工具未执行设备端 dpkg，也未验证桌面图标刷新或重启后的插件状态。
