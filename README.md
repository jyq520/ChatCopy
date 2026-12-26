# ChatCopy v1.0.0

快速复制游戏聊天内容到当前频道。 指挥官，只要他们有的你在聊天频道都能有。

## 能做什么

- 在每条聊天消息的起始行前显示 15×17 黄色剪贴板图标。
- 点击图标：复制该条消息的正文（不含时间戳、频道、公会、发言人），并自动填入当前聊天输入框，**不发送**。
- 图标随聊天滚动、新消息和换行实时移动；多行消息只在第一行前放一个图标。
- 支持公会、说、地图、联系人、队伍、系统、NPC 对话，以及聊天/物品链接。
- 快捷键：
  - `Ctrl+Alt+C`：显示/隐藏所有聊天图标
  - `Ctrl+Alt+X`：复制最新一条消息正文到剪贴板

## 实现方式

- 挂钩游戏文本解码回调 `Gw2-64.exe + 0x108D200`，在 `+5`（RVA `0x108D205`）处安装 5 字节 E9 detour，恢复地址 `0x108D20A`。
- 回调上下文 `ctx+0x30` 为该条聊天记录的 UI 对象 id；通过全局对象表（`base+0x2bc6ec8` 指针数组、`base+0x2bc6ed4` 数量）取得对象指针。
- 读取对象布局字段：`+0x30` left、`+0x34` bottom、`+0x38` right、`+0x3c` top；内容区为 `+0x20..+0x2c`。约每 25ms 轮询一次，校验对象指针、聊天行结构和可见区域，并去重后更新图标位置。
- 图标屏幕坐标：

  `x = 客户区 left + 对象 left − 18`
  `y = 客户区 bottom − 对象 top − 2`

- 点击图标时把消息正文写入剪贴板，再检测输入框是否已激活：已激活直接 Ctrl+V；未激活或显示“（按回车开始聊天）”时先按 Enter 激活再 Ctrl+V；不会按发送键。
- DLL 只依赖 Windows 系统库，不附带 PowerShell/OCR 辅助进程。

## 安装与使用

1. 安装 Nexus 并启用 **ChatCopyHook**（验证过的插件文件名为 `ChatCopyHook.dll`）。
2. 或手动把 `bin/ChatCopyHook.dll` 复制到 `C:\Game\jizhan2\addons\ChatCopyHook.dll`，重启游戏。
3. 进入游戏查看聊天，每条消息首行前出现黄色图标；点击图标即可复制并自动填入当前聊天输入框。
4. 首次登录或角色重进出现“（按回车开始聊天）”提示时，点击图标会先按 Enter 激活输入框再粘贴；已有聊天草稿时会直接粘贴，不会自动发送。

## 已知限制

- UI 对象字段偏移和全局对象表 RVA 只对应当前国服 `Gw2-64.exe`（2026-12-18）；游戏更新后可能需要重新确认。
- 只处理安装钩子后重新解码的聊天行；未被游戏重新解码的旧历史行可能没有图标。
- 自动粘贴依赖输入框区域像素检测；检测失败时只尝试 Ctrl+V，不按 Enter。
- 目前按 2560×1440 分辨率验证；其它分辨率或 UI 缩放可能需要适配。
- 第三方插件使用风险自负；不自动战斗、不挂机、不刷资源、不自动发送消息。

## 文件结构

```text
ChatCopy/
├─ bin/ChatCopyHook.dll       # 插件 DLL（v1.0.0）
├─ src/                       # C 源码
├─ build.ps1                  # 本地构建脚本
├─ tests/                     # selftest / test_lines
├─ docs/                      # 截图与测试记录
├─ tools/                     # 开发辅助脚本
├─ third_party/               # Nexus.h（MIT）
├─ README.md
├─ CHANGELOG.md
└─ LICENSE
```

## 构建

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
.\bin\selftest.exe
.\bin\test_lines.exe
```
