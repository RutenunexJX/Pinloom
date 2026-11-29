[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$CommandDll,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$SdkBin = $env:PINLOOM_EXPLORER_SDK_BIN
)
$ErrorActionPreference = 'Stop'
if (!$SdkBin) {
    $tool = Get-Command MakeAppx.exe -ErrorAction SilentlyContinue
    if ($tool) { $SdkBin = Split-Path -Parent $tool.Source }
    else {
        $kits = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' -ErrorAction SilentlyContinue).KitsRoot10
        if ($kits) {
            $SdkBin = Get-ChildItem (Join-Path $kits bin) -Directory | Where-Object {
                $_.Name -match '^\d+(\.\d+){3}$' -and (Test-Path (Join-Path $_.FullName 'x64\makeappx.exe'))
            } | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 | ForEach-Object { Join-Path $_.FullName x64 }
        }
    }
}
if (!$SdkBin) { throw 'Set PINLOOM_EXPLORER_SDK_BIN to the Windows SDK x64 directory containing MakeAppx.exe.' }
$make = (Get-Item -LiteralPath (Join-Path $SdkBin 'makeappx.exe')).FullName
$dest = [IO.Directory]::CreateDirectory($OutputDirectory).FullName
$stage = [IO.Directory]::CreateDirectory((Join-Path $dest ('payload-' + [guid]::NewGuid().ToString('N')))).FullName
try {
    $icons = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..\..\assets\icons')).FullName
    $compiler = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
    & $compiler /nologo /target:winexe /platform:x64 /optimize+ /codepage:65001 /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.Web.Extensions.dll "/win32icon:$icons\pinloom.ico" "/win32manifest:$PSScriptRoot\MarksEditor.manifest" "/out:$stage\PinloomMarks.exe" "$PSScriptRoot\MarksClient.cs" "$PSScriptRoot\MarksEditor.cs"
    if ($LASTEXITCODE) { throw 'The Pinloom marks editor failed to compile.' }
    Copy-Item -LiteralPath $CommandDll -Destination (Join-Path $stage 'PinloomExplorer.dll')
    $project = [IO.File]::ReadAllText((Join-Path $PSScriptRoot '..\..\CMakeLists.txt'))
    $version = [regex]::Match($project, 'project\s*\(\s*Pinloom\s+VERSION\s+(\d+\.\d+\.\d+)')
    if (!$version.Success) { throw 'Cannot resolve the Pinloom project version.' }
    $manifest = [xml]::new()
    $manifest.Load((Join-Path $PSScriptRoot 'AppxManifest.xml'))
    $manifest.Package.Identity.Version = '1.' + $version.Groups[1].Value
    $manifest.Save((Join-Path $stage 'AppxManifest.xml'))
    $assets = [IO.Directory]::CreateDirectory((Join-Path $stage Assets)).FullName
    Add-Type -AssemblyName System.Drawing
    $original = [Drawing.Image]::FromFile((Join-Path $icons 'pinloom-icon.png'))
    try {
        foreach ($entry in @{Store=50; Square44=44; Square150=150}.GetEnumerator()) {
            $bitmap = [Drawing.Bitmap]::new($entry.Value, $entry.Value)
            $graphics = [Drawing.Graphics]::FromImage($bitmap)
            try {
                $graphics.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
                $graphics.DrawImage($original, 0, 0, $bitmap.Width, $bitmap.Height)
                $bitmap.Save((Join-Path $assets ($entry.Key + '.png')), [Drawing.Imaging.ImageFormat]::Png)
            } finally { $graphics.Dispose(); $bitmap.Dispose() }
        }
    } finally { $original.Dispose() }
    & $make pack /o /d $stage /p (Join-Path $dest 'Pinloom.ExplorerMarks.msix')
    if ($LASTEXITCODE) { throw 'MakeAppx failed to package the Explorer menu.' }
} finally {
    $actual = (Get-Item -LiteralPath $stage).FullName
    if ([IO.Path]::GetDirectoryName($actual) -eq $dest -and [IO.Path]::GetFileName($actual) -match '^payload-[0-9a-f]{32}$') {
        Remove-Item -LiteralPath $actual -Recurse -Force
    }
}
