param([switch]$Test)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
New-Item -ItemType Directory -Path (Join-Path $projectRoot 'dist'),(Join-Path $projectRoot 'validation') -Force | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Install Visual Studio with Desktop development with C++ and Windows SDK.' }
$visualStudioRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudioRoot) { throw 'Visual C++ x64 build tools were not found.' }
$cmake = Join-Path $visualStudioRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (-not (Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
& $cmake -S $projectRoot -B (Join-Path $projectRoot 'build') -A x64
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
& $cmake --build (Join-Path $projectRoot 'build') --config Release --parallel
if ($LASTEXITCODE -ne 0) { throw 'C++ build failed.' }
if ($Test) {
    & (Join-Path $projectRoot 'build\Release\profile_tests.exe') (Join-Path $projectRoot 'validation\test-results.json')
    if ($LASTEXITCODE -ne 0) { throw 'Safety / restore tests failed.' }
    $smokeProcess = Start-Process -FilePath (Join-Path $projectRoot 'build\Release\OKWWDualPCProfileStudio.exe') -ArgumentList @('--render-smoke', ('"' + (Join-Path $projectRoot 'validation') + '"')) -PassThru -WindowStyle Hidden -Wait
    if ($smokeProcess.ExitCode -ne 0) { throw 'GUI smoke test failed.' }
    $windowProcess = Start-Process -FilePath (Join-Path $projectRoot 'build\Release\OKWWDualPCProfileStudio.exe') -ArgumentList @('--window-smoke', ('"' + (Join-Path $projectRoot 'validation') + '"')) -PassThru -WindowStyle Hidden -Wait
    if ($windowProcess.ExitCode -ne 0) { throw 'Native window/input smoke test failed.' }
}
Copy-Item -LiteralPath (Join-Path $projectRoot 'build\Release\OKWWDualPCProfileStudio.exe') -Destination (Join-Path $projectRoot 'dist\OKWWDualPCProfileStudio.exe') -Force
Get-FileHash -LiteralPath (Join-Path $projectRoot 'dist\OKWWDualPCProfileStudio.exe') -Algorithm SHA256
