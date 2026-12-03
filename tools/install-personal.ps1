param([string]$PersonalDefaults)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $projectRoot 'dist\OKWWDualPCProfileStudio.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw 'Build and validate first.' }
$destination = Join-Path $projectRoot 'installed'
New-Item -ItemType Directory -Path $destination -Force | Out-Null
# The journal and preferences remain in LocalAppData/OKWWProfileStudio.
Copy-Item -LiteralPath $exe -Destination (Join-Path $destination 'OKWWDualPCProfileStudio.exe') -Force
foreach ($name in 'README.md','LICENSE','THIRD-PARTY.md') {
    Copy-Item -LiteralPath (Join-Path $projectRoot $name) -Destination (Join-Path $destination $name) -Force
}
if ($PersonalDefaults) {
    Copy-Item -LiteralPath $PersonalDefaults -Destination (Join-Path $destination 'personal-defaults.json') -Force
}
$shell = New-Object -ComObject WScript.Shell
$desktop = [Environment]::GetFolderPath('Desktop')
$shortcutPath = Join-Path $desktop 'okww双机版一键配置工具.lnk'
$legacyShortcutPath = Join-Path $desktop 'OKWW 一键配置.lnk'
if ((Test-Path -LiteralPath $legacyShortcutPath) -and !(Test-Path -LiteralPath $shortcutPath)) {
    $legacyShortcut = $shell.CreateShortcut($legacyShortcutPath)
    if ($legacyShortcut.TargetPath -eq (Join-Path $destination 'OKWWProfileStudio.exe')) {
        Move-Item -LiteralPath $legacyShortcutPath -Destination $shortcutPath
    }
}
$shortcut = $shell.CreateShortcut($shortcutPath)
$shortcut.TargetPath = Join-Path $destination 'OKWWDualPCProfileStudio.exe'
$shortcut.WorkingDirectory = $destination
$shortcut.Description = 'OKWW DualPC Profile Studio · 配置预览、应用与恢复'
$shortcut.IconLocation = (Join-Path $destination 'OKWWDualPCProfileStudio.exe') + ',0'
$shortcut.Save()
Get-Item -LiteralPath (Join-Path $destination 'OKWWDualPCProfileStudio.exe') |
    Select-Object FullName,@{Name='Version';Expression={$_.VersionInfo.ProductVersion}}
