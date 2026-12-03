# OKWW DualPC Profile Studio 1.3.2 验证报告

2026 年 12 月 3 日，Windows x64。

- 首次公开版本使用中文名「okww双机版一键配置工具」与英文名「OKWW DualPC Profile Studio」。EXE 文件名为 OKWWDualPCProfileStudio.exe。
- MSVC x64 Release 构建通过，60 项核心测试及 20 项隐藏窗口交互检查通过。显示保护握手使用隔离文件。
- 主界面、预览、只读核验、切换用途提示及配置确认对话框均通过离屏渲染。参见 [预览](ui-preview.png)、[核验](ui-audit.png) 和 [切换提示](ui-role-toast.png)。截图使用测试数据。
- 应用支持 Windows 10/11 x64。游戏和显示设置的写入及恢复使用隔离测试数据验证。
