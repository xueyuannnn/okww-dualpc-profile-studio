param([string]$PersonalDefaults)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$distribution = Join-Path $projectRoot 'dist'
$executable = Join-Path $distribution 'OKWWDualPCProfileStudio.exe'
$versionMatch = [regex]::Match([IO.File]::ReadAllText((Join-Path $projectRoot 'CMakeLists.txt')), 'project\(OKWWDualPCProfileStudio VERSION ([\d.]+)')
if (-not $versionMatch.Success) { throw 'Project version not found.' }
$version = $versionMatch.Groups[1].Value
if (-not (Test-Path -LiteralPath $executable)) { throw 'Run tools/build.ps1 -Test first.' }
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

function Write-Archive([string]$ArchivePath, [System.Collections.IDictionary]$Entries) {
    $fileStream = [IO.File]::Open($ArchivePath, [IO.FileMode]::Create, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    $archive = New-Object IO.Compression.ZipArchive($fileStream, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($entryName in $Entries.Keys) {
            $entry = $archive.CreateEntry($entryName.Replace('\','/'), [IO.Compression.CompressionLevel]::Optimal)
            $entryStream = $entry.Open()
            $inputStream = [IO.File]::OpenRead($Entries[$entryName])
            try { $inputStream.CopyTo($entryStream) } finally { $inputStream.Dispose(); $entryStream.Dispose() }
        }
    } finally { $archive.Dispose(); $fileStream.Dispose() }
}

$sourceEntries = [ordered]@{}
foreach ($name in 'CMakeLists.txt','.clang-format','.gitattributes','.gitignore','README.md','HANDOFF.md','LICENSE','THIRD-PARTY.md') {
    $sourceEntries[$name] = Join-Path $projectRoot $name
}
foreach ($folder in 'src','assets','tools','tests','third_party') {
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $projectRoot $folder) -Recurse -File) {
        $relativeName = $file.FullName.Substring($projectRoot.Length + 1)
        $sourceEntries[$relativeName] = $file.FullName
    }
}
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $projectRoot 'validation') -File) {
    if ($file.Name -eq 'REPORT.md' -or $file.Name -in @('test-results.json','gui-smoke.json','native-window-smoke.json') -or $file.Name -like 'ui-*.png') {
        $sourceEntries[('validation/' + $file.Name)] = $file.FullName
    }
}
Write-Archive (Join-Path $distribution "OKWW-DualPC-Profile-Studio-$version-source.zip") $sourceEntries

$portableEntries = [ordered]@{
    'OKWWDualPCProfileStudio.exe' = $executable
    'README.md' = (Join-Path $projectRoot 'README.md')
    'LICENSE' = (Join-Path $projectRoot 'LICENSE')
    'THIRD-PARTY.md' = (Join-Path $projectRoot 'THIRD-PARTY.md')
    'JSON-LICENSE.txt' = (Join-Path $projectRoot 'third_party\JSON-LICENSE.txt')
}
Write-Archive (Join-Path $distribution "OKWW-DualPC-Profile-Studio-$version-portable.zip") $portableEntries
$archiveNames = @('OKWWDualPCProfileStudio.exe',"OKWW-DualPC-Profile-Studio-$version-source.zip","OKWW-DualPC-Profile-Studio-$version-portable.zip")
if ($PersonalDefaults) {
    $personalEntries = [ordered]@{}
    foreach ($key in $portableEntries.Keys) { $personalEntries[$key] = $portableEntries[$key] }
    $personalEntries['personal-defaults.json'] = (Resolve-Path -LiteralPath $PersonalDefaults).Path
    $personalName = "OKWW-DualPC-Profile-Studio-$version-personal.zip"
    Write-Archive (Join-Path $distribution $personalName) $personalEntries
    $personalHash = (Get-FileHash -LiteralPath (Join-Path $distribution $personalName) -Algorithm SHA256).Hash
    [IO.File]::WriteAllLines((Join-Path $distribution "SHA256-$version-personal.txt"),
        @($personalHash.ToLowerInvariant() + '  ' + $personalName), (New-Object Text.UTF8Encoding($false)))
}
$checksums = foreach ($name in $archiveNames) {
    $hash = Get-FileHash -LiteralPath (Join-Path $distribution $name) -Algorithm SHA256
    $hash.Hash.ToLowerInvariant() + '  ' + $name
}
[IO.File]::WriteAllLines((Join-Path $distribution 'SHA256.txt'), $checksums, (New-Object Text.UTF8Encoding($false)))
Get-ChildItem -LiteralPath $distribution -File | Select-Object Name,Length
