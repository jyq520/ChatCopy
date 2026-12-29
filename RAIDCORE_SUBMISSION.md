# Raidcore / Nexus Addon Library submission — ChatCopy

- **Name:** ChatCopy
- **Author:** jyq520
- **Short Summary:** 快速复制游戏聊天内容到当前频道。 指挥官，只要他们有的你在聊天频道都能有。
- **Signature:** `0x434B4831`
- **Release Source URL:** https://github.com/jyq520/ChatCopy
- **Direct Download URL:** https://github.com/jyq520/ChatCopy/releases/latest/download/ChatCopy.dll
- **Custom URL:** `chatcopy`（如被占用可用 chatcopy-gw2）
- **Visibility:** Public（提交后等待审核；审核通过才出现在库）
- **Categories:** Quality of Life (QoL), User Interface (UI)
- **Cover Image:** docs/icons-inline.png
- **Version:** 1.0.4 (GitHub release tag `v1.0.4`, DLL GetAddonDef = 1.0.4.0)

## Declared labels (per Raidcore Addon Policy)

- **Memory Access** — reads game UI object table/layout rectangles via a hooked text callback.
- **Modification** — installs a 5-byte runtime detour at the game's decoded-text callback and draws 15×17 overlay icons beside chat lines.
- **Macro Usage** — clicking an icon sends Enter (activate chat) and Ctrl+V (paste) to the chat input; no message is sent.
- **AI Notice** — developed with AI-assisted code and documentation; AI-disclosure label should be shown.

## Page Content (draft)

# ChatCopy

快速复制游戏聊天内容到当前频道。 指挥官，只要他们有的你在聊天频道都能有。

## 功能

- 在原生聊天消息起始行前显示 15×17 剪贴板图标；图标下沿与时间戳括号底边对齐。
- 直接读取游戏 UI 对象的布局矩形，滚动、新消息、换行时实时跟随；不使用 OCR、不按宽度猜行。
- 点击图标：复制该条消息正文到剪贴板，并自动填入当前聊天输入框（**不发送**）。
- 首次登录/角色重进出现“（按回车开始聊天）”提示时，会先按 Enter 激活输入框再粘贴；输入框已激活时直接粘贴，不会按 Enter 发送已有草稿。
- 支持公会、说、地图、联系人、队伍、系统、NPC 对话及聊天/物品链接；午夜后单数字小时时间戳也可以捕获。
- 同一消息重放去重；多行消息只在第一行前放一个图标。

## 安装

1. 安装 Nexus 并通过 Nexus 安装/启用 ChatCopy。
2. 或在 GitHub Release 下载 `ChatCopy.dll`，放到 `C:\Game\jizhan2\addons\`，重启游戏后在 Nexus 启用。

## 快捷键

- `Ctrl+Alt+C`：显示/隐藏聊天行首图标
- `Ctrl+Alt+X`：复制最新一条消息正文到剪贴板（不自动粘贴）

## 来源与更新

- GitHub: https://github.com/jyq520/ChatCopy
- Releases: https://github.com/jyq520/ChatCopy/releases
- Nexus 更新源：GitHub Releases（v1.0.4）

## 已知限制与说明

- 仅针对当前国服 `Gw2-64.exe`（2026-12-18 版本）的 UI 结构；游戏更新后若偏移变化可能需要更新。
- 只捕获安装/重新解码后的聊天行；未重新解码的旧历史行不会凭空显示图标。
- 点击后的粘贴依赖输入框焦点；插件不会自动按发送键。
- 第三方程序使用风险自负；本插件不自动战斗、不挂机、不刷资源、不自动发送消息。

## 源码许可

MIT License（见仓库 LICENSE）；第三方 Nexus.h 许可见 third_party/NOTICE.md。
