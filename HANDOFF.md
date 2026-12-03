# OKWW DualPC Profile Studio

1.3.2 统一应用、EXE、压缩包及桌面快捷方式命名，继续使用原设置及恢复目录。

1.3.1 将预览、核验和配置检查整合到原生窗口，统一过渡效果和确认样式。对应的无前台测试与截图由 `tools/build.ps1 -Test` 生成。

1.3.0 增加游戏画面与 NVIDIA 滤镜的核验。运行 `--audit-graphics <报告.json>` 可在后台读取状态。运行 `--preview-auto detected <报告.json>` 核对当前快捷方式、角色及配置文件。详见 README 与验证报告。

这是从 1.0.0 源码包延续的独立 C++ / Direct2D 配置工具，不是 OKWW 主程序升级。Windows 10/11 x64，静态 C++ 运行库；沿用现有 WinSQLite3 等系统依赖。

## 本次适配

- src/okww.cpp 从桌面快捷方式和相邻安装识别 OKWW，读取 PACKAGE.json 的 release_version。原生版使用 native-full-data/dualpc.json；同目录存在源码版配置时优先原生配置。允许直接选安装目录、数据目录、配置 JSON 或 EXE。
- 自动识别采集卡控制端后选择副机方案。native-device-settings.json 是独立设备草稿；只修改相应尺寸字段，不用生效配置覆盖其他草稿值。
- 采集卡只同步宽高与远端桌面尺寸；桌面/网页来源只同步远端桌面尺寸。保留已有 fps、source、backend、fourcc、crop、推理尺寸、stale_after、设备/窗口目标、校准和盒子连接参数。现有裁剪超出新尺寸时拒绝。
- 原生进程名 OKWW-DualPC-Native-Dev.exe 现在能被正确识别。按进程路径匹配配置；应用和恢复前及文件写入时检查，包含托盘实例。源码 Python 版仍需用户手动退出。
- 应用按钮先生成只读预览，再使用该计划。Session::apply 在写入备份之前校验预览对应的原值；发生外部变更时拒绝写入。
- --preview-okww <安装目录> <输出JSON> 只读生成尺寸预览，不包含连接凭据。现有 UI/CLI 测试模式继续禁止更改实际系统设置。

## 构建和交付

tools/build.ps1 -Test 从本工程构建；tools/package.ps1 从 CMake 获取版本生成标准便携包、源码包及 SHA256。可选 -PersonalDefaults 生成本地个人包，标准包和源码包不含该文件或恢复日志。

tools/install-personal.ps1 更新 installed/OKWWDualPCProfileStudio.exe 与桌面快捷方式。用户日志和偏好仍存于 LocalAppData/OKWWProfileStudio；已有偏好优先，安装器不改这个目录。安装旁的 personal-defaults.json 只用于首次启动。

## 验证与边界

先看 validation/REPORT.md 和 test-results.json。验证包括原生配置、不同草稿同步、精确字节恢复、不同采集来源、预览冲突及真实隔离进程的运行中保护；另有原有游戏数据库、系统备份、显示保护进程测试。

未为了验证而切换用户的真实显示/鼠标/HDR/电源设置，未连接硬件或运行游戏；没有游戏效果或延迟结论。本工具尚无 Win7 兼容产物。不要把主项目的 Win7 源码审计当成本工具或完整 Win7 包的验收。

## 1.2.0 变更

默认使用自动方案。src/recommendations.cpp 负责设备模式和场景推荐；App::refreshAutomatic 在预览前刷新推荐，advanced_ 仅在用户展开高级设置时保留手调开关。自动模式保留多屏和镜像拓扑，没有可用模式或目录时跳过相应项目。

SDR 处理在 sdrPlan 中按目标判断；windows_system.cpp 对同一 GDI 显示源的多个 CCD 目标逐个查询，不再要求唯一。无 HDR、HDR 关闭、驱动不支持或查询失败均为可跳过项。Display::targetCount 区分独立输出、镜像输出和未知拓扑，自动模式不重写后两者。

--preview-sdr <报告.json> 与 --preview-auto <0/1/2> <报告.json> 是只读验证入口。49 项核心测试、GUI 和 Win32 消息循环检查见 validation/REPORT.md。本工具仍要求 Windows 10/11 x64。
