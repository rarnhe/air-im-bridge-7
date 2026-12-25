# 实现SMS劫持

做出**100% 原生质感**的复古现代化改造——锁屏弹窗、顶部横幅、提示音、角标、甚至 Spotlight 搜索全都能免费蹭到系统原生的能力。

要实现这个效果，**核心战场不在前台的 `MobileSMS.app`，而在后台的 `imagent` 守护进程**。

### 整体架构思路

`MobileSMS.app` 只是一个负责画界面的壳，真正管收发、写 `sms.db`、以及通知 `SpringBoard`（BulletinBoard）弹锁屏和横幅的，是常驻后台的 **`imagent`**。

```text
[MobileSMS.app (气泡界面)]
       ▲  ▼  (系统原生 XPC/Mach 通信)
[imagent 进程 + 你的 Tweak (核心枢纽)]
   ├── 拦截发出 (上行) ──► 本地 Socket / HTTP ──► [你的自定义后台 (JS/Windows)]
   └── 注入回复 (下行) ◄── 本地 Socket / HTTP ◄── [你的自定义后台 (JS/Windows)]
       │
       ▼ (自动触发)
[sms.db 落库] + [SpringBoard 锁屏/横幅/声音/角标]

```

用 Theos 写一个同时注入 `MobileSMS` 和 `imagent` 的 Tweak（在 `.plist` 的 `Filter -> Executables` 里同时填 `MobileSMS` 和 `imagent`），拆解为三关：

---

### 第一关：绕过 iPad 的 iMessage 登录锁

iPad 没有蜂窝短信，未登录 Apple ID 时打开“信息”会被全屏登录向导（`CNFRegWizardController`）拦住，且发送按钮是灰的。

* **做法**：Hook `IMCore` / `IMDaemonCore` 里的账号状态（主要是 `IMAccount` 和 `IMDAccount`）：
* 伪造 `isConnected`、`isActive` 返回 `YES`。
* 伪造 `registrationStatus` 返回已注册状态（通常是 `5`，对应 `IMAccountRegistrationStatusRegistered`）。
* 伪造 `loginStatus` 返回已登录状态（`4`，对应 `IMAccountLoggedIn`）。


* **效果**：系统会认为你的 iMessage 已经连上苹果服务器，直接放行进入对话列表，并且气泡会是原生的蓝色。

---

### 第二关：拦截发出的消息（上行）

当你在“信息”里给特定虚拟联系人（比如新建一个联系人叫 `Assistant`，邮箱填 `bot@local`）发消息时：

* **Hook 目标**：`imagent` 中 `IMDaemonCore.framework` 的 `IMDServiceSession`（核心发送方法在 iOS 7 上通常是 `-sendMessage:toChat:style:` 或带 `account:` 的变体）。
* **逻辑**：
1. 检查目标 `chat` 或接收者是不是 `bot@local`。如果不是，直接 `%orig` 放行。
2. 如果是 `bot@local`：**不要调用 `%orig`**（否则它会去连苹果服务器然后报红色感叹号）。
3. 手动调用 `IMDServiceSession` 的本地状态回调（如 `didSendMessage:forChat:style:`），让界面立刻把这条消息标记为“已送达”。
4. 提取消息正文，通过异步 HTTP POST 或 Unix Domain Socket 发给你的自定义后台。



---

### 第三关：注入后台回复，触发原生通知（下行）

这是最爽的一步。不要去直接写 `sms.db`，而是让 `imagent` 自己以为“收到了一条新 iMessage”。

* **做法**：
1. 在注入 `imagent` 的 Tweak 初始化时，在后台线程起一个极简的本地监听（比如 `127.0.0.1:某个端口` 的轻量 Socket 或 Unix Socket）。
2. 当你的后台处理完逻辑，往这个本地端口发一段 JSON：`{"sender": "bot@local", "text": "任务已完成"}`。
3. Tweak 收到后，在 `imagent` 主线程构造一条 **`FZMessage`** 对象（**关键避坑**：iOS 8+ 改成了 `IMMessageItem`，但 **iOS 7 用的是 `IMFoundation.framework` 里的 `FZMessage`**），填好 `sender`、`body`（`NSAttributedString`）、`time`、`guid`（随机 UUID）和 `flags`（标记为入站消息）。
4. 调用 `IMDServiceSession` 的接收方法（如 `didReceiveMessage:forChat:style:`）。


* **效果**：`imagent` 会自动完成落库、刷新气泡，并在锁屏或桌面弹出原生的 iOS 7 通知横幅与提示音。

---

### 实操第一步建议

因为 iOS 7 的私有框架头文件在不同小版本（7.0.x vs 7.1.x）方法签名略有差异，**不要盲写 Hook**，建议先做两件事：

1. **提取真实头文件**：直接从你这台 iPad 的 dyld shared cache 里，或者找对应 iOS 7 版本的 `IMDaemonCore.framework`、`IMCore.framework`、`IMFoundation.framework` 做 `class-dump`，确认 `IMDServiceSession` 和 `FZMessage` 的准确方法签名。
2. **先打通“下行注入”**：先不管拦截发送，写一个极简 Tweak 注入 `imagent`，用命令行发个信号触发一次伪造的 `FZMessage` 入站。只要锁屏能成功弹出一条来自 `bot@local` 的原生通知，整个项目的 80% 难点就攻克了。

现成的 Theos 编译环境，先帮你整理一份针对 `imagent` 的最小化 Tweak 骨架（含本地 Socket 监听和 `FZMessage` 构造逻辑），还是先看怎么从设备上 dump 出准确的方法签名？

---

# 实现通知劫持

如果想让横幅稳定显示在屏幕底部并正确适配 iPad 横竖屏，最可控的方式是**写一个注入 `SpringBoard` 的轻量级 Tweak**。以下是核心实现思路：

### 1. 定位目标类（以 iOS 7/8 为例）

通知横幅由 `SpringBoard` 进程统一渲染，核心类集中在 `SBBanner*` 与 `SBBulletinBanner*`：

* **`SBBulletinBannerController`**：负责通知队列、弹出时机与消失逻辑。
* **`SBBannerContainerViewController` / `SBBannerContainerView`**：负责横幅的容器布局、滑入/滑出动画和手势交互。
* **`SBBannerContextView`**：实际承载通知内容（图标、标题、正文）的视图。

> 注：如果是 iOS 10 及以上系统，架构已重构为 `UserNotificationsUIKit`，核心类变为 `SBNotificationBannerDestination` 与 `NCNotificationShortLookViewController`。

---

### 2. 核心 Hook 思路（Logos 骨架）

仅仅修改最终显示的 `frame.origin.y` 会导致动画穿帮（横幅会从顶部瞬间掉到底部）。完整实现需要同时接管**布局坐标**和**进出场动画的起止位置**：

```objc
%hook SBBannerContainerView

- (void)layoutSubviews {
    %orig;
    
    // 获取当前横幅内容视图（不同小版本 ivar/property 名需用 class-dump 确认）
    UIView *bannerView = [self bannerView];
    if (!bannerView) return;

    CGRect superBounds = self.bounds;
    CGRect frame = bannerView.frame;

    // 1. 留出底部安全边距（避开控制中心边缘手势）
    CGFloat bottomMargin = 20.0;
    frame.origin.y = superBounds.size.height - frame.size.height - bottomMargin;
    bannerView.frame = frame;
}

%end

```

在 `SBBannerContainerViewController` 中，还需处理进出场动画：

* **原生逻辑**：初始位置 `y = -height` → 动画滑入至 `y = 0` → 消失时滑回 `y = -height`。
* **底部逻辑**：将隐藏状态的 `y` 改为 `superBounds.size.height`（屏幕底边之外），让横幅**从下往上滑出**，超时后向下滑回屏幕外。

---

### 3. iPad 适配的 3 个关键坑点

1. **横竖屏坐标系**：在老版本 iOS（尤其是 iOS 7）中，`[UIScreen mainScreen].bounds` 不会随设备旋转自动交换宽高。计算底部 `y` 坐标时，**务必使用 `self.bounds.size.height`（容器自身坐标系）**，不要直接用屏幕绝对高度。
2. **手势方向与控制中心冲突**：原生横幅支持“向上滑关闭”。移到底部后，向上滑关闭不符合直觉，且底部边缘容易误触控制中心。建议：
* 给横幅底部留出 `15pt ~ 30pt` 的间距（如上面代码中的 `bottomMargin`）。
* Hook 容器内的滑动手势回调，将关闭判定从 `translation.y < 0` 改为 `translation.y > 0`（改为**向下滑关闭**）。


3. **软键盘遮挡**：如果正在打字时收到通知，底部横幅会被键盘挡住。可以监听 `UIKeyboardWillShowNotification` / `UIKeyboardWillHideNotification`，在键盘弹出时把 `bottomMargin` 动态加上键盘高度，或者直接将横幅所在 `UIWindow` 的 `windowLevel` 提至键盘之上。

---

### 4. 验证方法

建议先用 **FLEXall / FLEXing** 在真机上注入 `SpringBoard`，触发一条测试通知后直接用视图检视器点选横幅，能立刻看到当前系统小版本准确的视图层级、类名和 `frame` 变化，比盲猜头文件快得多。
