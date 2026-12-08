# Pixel Pet Station 像素宠物小站

ESP32-S3-Touch-LCD-3.49 V2 / Rev1.1 的像素宠物桌面屏。单屏显示 Claude Code 与 Codex 的任务状态；Codex 区域显示两种剩余额度、重置时间和可用积分余额。支持 USB / 蓝牙连接、电量估算，以及通过蓝牙传回电脑的语音输入。

## 桌面助手

- 空闲超时后进入低亮度黑底时钟，仅显示时间和电量。点击实体键或触摸即可退出。电脑任务和通知继续同步，唤醒由实体键或触摸触发。
- 开机进入时钟首页。点 Claude Code 或 Codex 宠物进入 AI 工作台，左上角有返回时钟的箭头。
- 点「应用」可在 Mac 上打开微信、钉钉、飞书或 Lark、Teams（协作）、Outlook（邮件）和 Codex（编程）。小板收到 Mac 返回的启动结果后显示反馈。
- 在小板右上角齿轮开启「通知转发」，然后在 Mac 的「系统设置 → 隐私与安全性 → 辅助功能」允许「像素宠物桌面助手」。支持微信、钉钉、飞书或 Lark、Teams 和 Outlook。消息来自 Mac 实际显示、且能识别来源的系统通知横幅。专注模式或应用关闭横幅时，部分通知可能收不到。
- 通知默认只显示应用名。开启「消息预览」后，可在消息详情查看系统横幅可见的标题、副标题和正文。消息页的「Mac 未读」来自 Dock 应用徽标，应用图标的红点和数字随 Mac 更新。点「Mac 未读」条目可直接打开对应应用，通知详情也有打开应用的按钮。首页的消息数字统计小板收到且尚未查看的通知。消息列表在板上临时保留。电脑锁屏、预览关闭或连接中断时清除预览内容。

Mac 本地识别语音，在小板显示识别结果，用户确认后再创建所选助手的任务。按一次实体键开始录音，再按一次结束，点击宠物可选择目标。余额和额度读取依赖本机 Codex 登录与返回的数据。

## 界面设计

根据实际小板界面绘制，图中数据仅作展示。

![像素宠物小站主界面](design/current-screen.png)

## 目录

- `firmware/PetStation/`：ESP32 Arduino 固件及其设备驱动，基于微雪示例；原示例许可证见 `firmware/LICENSE.waveshare`。
- `bridge.py`、`codex_usage.py`、`pet_event.py`：Mac 本机桥接、额度读取与任务事件。
- `voice_pipeline.py`、`voice-helper/`、`ble-helper/`：本地语音流程、确认和结果窗口源码、蓝牙助手源码。
- `vendor/serial/`：项目使用的 pyserial 代码。
- `design/`：界面设计参考图。

## 本机运行与构建说明

目前电脑上的运行服务安装在 `~/Library/Application Support/PixelPetStation/`，由 `~/Library/LaunchAgents/local.pixel-pet-station.plist` 启动。这里的仓库是项目源码目录，修改源码后需要另外部署到运行目录；仓库不自动覆盖正在运行的服务。

固件构建需要 ESP32 Arduino 核心和微雪示例所带的 LVGL 8 库，板型为 ESP32-S3，16 MB Flash，OPI PSRAM，CDC on boot，default_8MB 分区。编译还需要本机私有的 `firmware/PetStation/ble_identity.h` 和 `voice_key.h`：它们与电脑运行目录内对应的设备密钥必须匹配。仓库通过 `.gitignore` 排除了这些密钥、日志、备份、录音、语音模型和编译出的 app。迁移到另一台机器需要安全地转移或重新配对密钥，并单独安装语音模型和依赖。

`voice-helper/` 中保留 macOS 小程序源码与 Info.plist；需要编译为对应的 `.app`，并放入运行目录。`ble-helper/PixelPetBluetooth.swift` 也需要编译并打包为蓝牙助手。现有安装还需要 `faster-whisper` 本地依赖及模型，完整的一键安装脚本尚未提供。

构建桌面助手时，运行 `bash desktop-helper/build.sh "/目标目录/desktop-helper/PixelPet Desktop.app"`。部署时将 `desk_station.py` 和 `desk_link.py` 与 `bridge.py` 放在同一目录，同步更新蓝牙助手与小板固件。通知预览与应用启动请求通过现有配对密钥认证加密，USB 与蓝牙均支持。

电量是根据电压估算；状态依赖 Codex / Claude Code 的本地事件钩子。语音任务必须经过确认后才会发送。

## 小板语音交互

录音经本地识别后在小板显示，触摸确认或取消。结果可滚动、翻页，选择继续聊后下一段语音沿用同一助手会话。识别及结果文本通过 AES-GCM 认证加密蓝牙传输；蓝牙断开时待确认任务不会自动发送。固件包含中文字库；屏幕不支持的字符在结果中以问号显示，无法完整显示的识别文本不会允许发送。
