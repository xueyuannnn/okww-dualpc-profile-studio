# okww双机版一键配置工具

**OKWW DualPC Profile Studio** 是面向 OKWW 双机版的 Windows 10/11 x64 配置工具，支持应用前预览、备份与恢复。双击 `OKWWDualPCProfileStudio.exe` 或桌面的「okww双机版一键配置工具」即可使用。

[下载最新版便携包](https://github.com/xueyuannnn/okww-dualpc-profile-studio/releases/latest)

界面采用白蓝配色、分层白色卡片、柔和阴影、渐变按钮。包含侧栏平滑移动、页面淡入和位移、开关缓动、悬浮反馈和流动画面示意。尊重 Windows 的减少动画设置，也可以点击左下角“动效”切换。工具打开时读取系统状态；点击应用后才更改所选设置。

「预览改动」和「只读核验」沿用主界面的侧栏、卡片和过渡动画。内容可用滚轮、滚动条或 Page Up／Page Down 翻阅，按 Esc 可返回。预览页可进入应用确认。切换用途和配置的提示显示在按钮下方的状态栏。


1.3.0 已对照 OKWW 双机版 beta.122。进入「游戏设置检查」并点击「只读核验」，可查看本机 DLSS、游戏滤镜、游戏和 Windows HDR、NVIDIA 滤镜。默认根据桌面快捷方式和设备配置识别游戏主机、采集或远程副机及原版单机。旧版本自动记录的安装目录会让位给当前快捷方式，手动指定的目录仍可使用。

HDR 已关闭、不支持 HDR 或驱动无法查询时，预览会给出对应状态并继续。对于镜像输出，分别检查每一台显示设备。Windows 提供独立 HDR 接口时，工具仅操作 HDR 开关。

1.1.0 适配已交付的 OKWW 原生版配置：从桌面快捷方式识别安装位置和 `PACKAGE.json` 版本；同时备份、同步 `dualpc.json` 与 `native-device-settings.json`。采集卡控制端自动选择副机方案。显示刷新率不再覆盖采集帧率，现有 1080p240 配置可以保持 240 FPS。

支持应用前预览、预览变更检测，以及原生 OKWW 正在运行时的配置写入/恢复保护。关闭 OKWW 时请退出托盘；源码 Python 版仍需手动确认进程已退出。预览只展示路径和尺寸等配置项，隐藏盒子连接凭据。

## 使用

1. 把 EXE 复制到需要配置的那台电脑，以日常登录游戏的 Windows 用户运行。先退出鸣潮和 OKWW。通常无需管理员权限；遇到受保护目录写入失败时，应用会报错并尝试撤销已写入项目。
2. 在首页选择“双机 · 游戏主机”“副机 / 远程使用”或“本机单机运行”。主机指运行游戏、向采集卡输出 HDMI 的电脑；副机指运行采集和推理的电脑。
3. 默认使用自动方案，无需选择分辨率、刷新率、HDR/SDR、输入或电源开关。优先沿用已有 16:9 模式与刷新率；需要调整时只从设备已报告的模式中选择。镜像输出、拓扑不可查询或没有可用模式时保留桌面，其他项目继续处理。保留其他屏幕。需要手调时点“高级设置”。
4. 自动识别游戏和 OKWW 目录；未识别的项目自动跳过并记录原因，可在“游戏设置检查”补选目录。游戏目录可选启动器根目录、`Client` 或 `Saved`，需先运行过一次游戏。副机不修改游戏文件。
5. 在副机上自动识别桌面 OKWW 快捷方式，也可选择安装目录、`native-full-data`、`dualpc.json` 或源码配置目录，开启尺寸同步。安装目录内优先使用原生版的 `native-full-data/dualpc.json`。此工具不通过网络直接管理另一台电脑；需要在哪台电脑改设置，就在哪台电脑运行。Windows RDP 会话自动选副机方案，不尝试切换实体显示器。
6. 先点“预览改动”查看目标文件与改动，再点“一键配置并备份”。预览后文件发生变化会停止，要求重新预览。更改实体显示后，20 秒内点击“画面正常，保留”；超时主窗口会恢复，独立保护进程也会监督这一步。
7. 挂完后先退出游戏和 OKWW，再点击“恢复原设置”。也可以关闭工具并选择保留配置，结束后重新打开同一 EXE 恢复。备份在当前 Windows 用户的本地应用数据目录，不依赖 EXE 放在哪里。

## 自动配置的范围

| 项目 | 行为与适用范围 |
| --- | --- |
| 桌面显示 | 通过 Windows CCD API 请求 16:9 分辨率、刷新率和保持纵横比缩放。游戏主机可只启用选定输出。回读尺寸、刷新率和缩放，不接受静默回退为拉伸。 |
| 游戏全屏 | 修改已识别的 `LocalStorage.db` 设置键，并同步 `GameUserSettings.ini`，请求无边框全屏和所选尺寸。16:10、超宽屏可保留黑边。 |
| 游戏画面 | 在游戏主机和单机上将已识别的 DLSS 超分辨率、DLSS 帧生成、垂直同步和动态模糊设为关闭，并在游戏 INI 关闭 HDR 输出。默认请求 60 FPS，高级设置可选 120 FPS。 |
| 鸣潮全局滤镜 | 目标为「默认」。已有游戏配置无法确定当前预设时，工具给出游戏菜单位置。进入「设置 → 图像 → 图像显示模式 → 全局滤镜设置」核对「默认」。 |
| NVIDIA 滤镜 | NVIDIA App 的「设置 → 功能」页打开且「浮窗」下的「游戏滤镜及照片模式」可读取时，自动核验总开关。开启时列入应用及恢复计划，关闭时跳过。应用或恢复期间须保持该设置页可访问。旧版 GeForce Experience 会显示游戏内滤镜入口。 |
| 鼠标 | 主机/单机设为 Windows 6/11，即 SPI 速度值 10；关闭提高指针精确度对应的加速度，清除指针轨迹。副机方案不改鼠标。 |
| 辅助键快捷键 | 关闭粘滞键、筛选键、切换键的快捷触发与确认弹窗；保留辅助功能本身的启用状态和其他参数。 |
| 电源 | 原电源计划在接电状态下不自动息屏和睡眠；电池模式、合盖、锁屏策略保持原样。 |
| HDR | 按每个匹配输出检查；只将已开启的 HDR 关闭。已关闭、不支持、无法查询或没有可匹配目标时跳过，无需手动关闭开关。镜像输出可分别查询；副机方案不改。 |
| Windows 游戏录制 | 默认保持现状。开启此选项后，备份并关闭当前用户的 AppCaptureEnabled / GameDVR_Enabled。重启游戏后核对。 |
| OKWW 双机配置 | 自动模式沿用已有采集模式、帧率、推理尺寸、裁剪与盒子桌面坐标，核对原生采集卡的 NV12 格式，以及当前来源的识别尺寸是否为 16:9 且至少 1280×720。高级模式可按所选尺寸同步正在使用的采集卡和外接盒子。工具分别处理生效配置和设备草稿。 |

游戏内另需核对默认亮度、关闭自动奔跑、游戏与 OKWW 语言及按键一致、队伍主声骸、夜间模式与第三方叠加层。工具显示本地奔跑设置的记录值供核对。

“全屏无拉伸”指完整 16:9 内容按比例显示，必要时留黑边。GPU 驱动、显示器 OSD、采集卡或远程软件若另外执行拉伸，需要在这些设备/软件里核对。系统 API 写入成功不能代替检查实际 HDMI 和采集画面。

## 备份与恢复

默认目录：`%LOCALAPPDATA%\OKWWProfileStudio`。在界面中可直接打开。

- `active.json`：带 SHA256 完整性校验的恢复记录，记录 Windows 设备/用户身份、所选项目、原值、目标值、实际回读值及事务状态。
- `history/<会话编号>/session.json`：恢复完成的历史记录。
- `history/<会话编号>/LocalStorage-N.db`：通过 SQLite Backup API 产生的一致性数据库副本，可包含 WAL 中已提交的数据。
- `preferences.json`：界面选择、目录和动画偏好，不包含盒子密码或账号登录信息。
- `last-session.log`、`environment-report.json`：操作日志与手动导出的只读诊断。
- `display-protection*.log`：独立显示保护进程的恢复或错误记录。

所有原值先持久写入并刷盘，然后才修改设置。已有未恢复会话时禁止再次应用，避免覆盖最初备份。恢复按反向顺序执行。文件保存完整原始字节，保留 BOM/UTF-16 编码；数据库按对应设置键还原，不用整个旧数据库覆盖游戏新产生的其他数据。

如果配置期间其他程序又修改了同一项目，正常恢复会保留备份并提示冲突，不静默覆盖。请查看日志，关闭占用程序，将相应项恢复到工具应用后的状态再重试，或交给后续 Codex 根据恢复记录协助处理。切勿删除仍待恢复的 `active.json`。备份绑定这台 Windows 设备及用户，不能拿到另一台电脑直接套用。

独立保护进程在首次写入前完成命名事件握手。显示更改开始后，主界面给予约 20 秒确认；保护进程在约 22 秒仍未确认或主进程退出时尝试恢复。必要时它只结束已验证为同一 EXE 的配置工具进程，再恢复。已确认的正常挂机配置不会因关闭工具而被保护进程撤销。断电、系统/驱动失去响应或原显示设备断开时无法承诺自动恢复；重开工具后仍保留恢复入口。

## 开发与验证

需要 Visual Studio 的“使用 C++ 的桌面开发”、CMake 和 Windows 10/11 SDK：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\build.ps1 -Test
```

运行时不依赖上述开发工具。MSVC 使用静态运行库；SQLite 来自 Windows 自带的 WinSQLite3。唯一随源码带入的第三方头文件为 nlohmann/json 3.12.0。

仅读诊断与界面测试：

```powershell
.\dist\OKWWDualPCProfileStudio.exe --diagnose "C:\Temp\okww-environment.json"
.\dist\OKWWDualPCProfileStudio.exe --audit-graphics "C:\Temp\okww-graphics.json"
.\dist\OKWWDualPCProfileStudio.exe --preview-auto detected "C:\Temp\okww-automatic.json"
.\dist\OKWWDualPCProfileStudio.exe --render-smoke "C:\Temp\okww-ui"
.\dist\OKWWDualPCProfileStudio.exe --window-smoke "C:\Temp\okww-window-ui"
.\dist\OKWWDualPCProfileStudio.exe --preview-okww "D:\OKWW" "C:\Temp\okww-preview.json"
```

GUI 程序从 PowerShell 启动不会总是同步等待，可用 `Start-Process -Wait`。测试只写临时文件、示例 SQLite 和专用测试注册表值，不切换本机真实显示、鼠标、电源或 HDR。真实硬件与游戏效果仍需验收，详见 `validation/REPORT.md`。

继续开发的阅读顺序见 `HANDOFF.md`。

`tools/package.ps1` 生成与 CMake 版本一致的标准便携包、源码包和 SHA256。可用 `-PersonalDefaults <本地JSON>` 生成仅留本机的个人包；个人包只增加初始偏好，不含游戏数据或备份。`tools/install-personal.ps1` 更新独立安装并保留 `%LOCALAPPDATA%/OKWWProfileStudio` 的偏好和恢复日志，创建或更新「okww双机版一键配置工具」桌面快捷方式。已有偏好优先于个人包默认值。

本工具仍要求 Windows 10/11 x64；未验证 Windows 7。主程序的 Win7 实验目标状态独立维护，本工具不能作为该目标的兼容证明。

## 参考接口

- 鸣潮官方列出的六种全局滤镜包含「默认」。[库洛游戏全局滤镜说明](https://wutheringwaves.kurogames.com/en/main/news/detail/2801)
- NVIDIA App 提供独立的游戏滤镜及照片模式开关。[NVIDIA App 更新说明](https://www.nvidia.com/en-us/software/nvidia-app/release-highlights/)

- [OKWW 官方设置说明](https://ok-script.com/ok-ww/)：语言、按键、亮度、帧率与其他检查项。
- [Microsoft SetDisplayConfig](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setdisplayconfig) 与 [DISPLAYCONFIG_SCALING](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ne-wingdi-displayconfig_scaling)：显示拓扑和纵横比。
- [Microsoft SystemParametersInfoW](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-systemparametersinfow)：鼠标与辅助键。
- [Microsoft 电源接口](https://learn.microsoft.com/en-us/windows/win32/power/power-management-functions)。
- [SQLite Backup API](https://www.sqlite.org/backup.html)：一致性数据库副本。
- 游戏字段参考：[FastChen 原始设置实体](https://github.com/FastChen/Wuthering-Waves-Tool/blob/master/src/Wuthering%20Waves%20Tool/GameQualitySettingEntity.cs)、[新分散键结构的只读检查脚本](https://github.com/morshedmilton/wuthering-waves-stutter-fix/blob/main/tools/read-game-settings.ps1)。这些是版本相关的公开源码证据，不能保证所有游戏版本均相同。
