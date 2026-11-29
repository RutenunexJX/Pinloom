param(
    [Parameter(Mandatory)][string]$SourceArchive,
    [Parameter(Mandatory)][string]$BuildDirectory,
    [string]$ToolsRoot = 'D:\AppSuite\Dependencies\SumatraPDF-Tools',
    [ValidateRange(1,32)][int]$Jobs = 4,
    [switch]$SkipReferences
)
$ErrorActionPreference = 'Stop'
$archive = (Resolve-Path -LiteralPath $SourceArchive).Path
$build = [IO.Path]::GetFullPath($BuildDirectory)
$source = Join-Path $build 'reader-source'
if (!(Test-Path -LiteralPath $source)) {
    [IO.Directory]::CreateDirectory($build) | Out-Null
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($archive, $source)
}
$hooks = Join-Path $PSScriptRoot 'deskgrid\reader-hooks.patch'
# Keep Git from finding the enclosing Pinloom checkout when patching the isolated source.
$previousCeiling = $env:GIT_CEILING_DIRECTORIES
try {
    $env:GIT_CEILING_DIRECTORIES = $build
    & git -C $source apply --no-index --reverse --check --whitespace=nowarn $hooks 2>$null
    if ($LASTEXITCODE -ne 0) {
        & git -C $source apply --no-index --check --whitespace=nowarn $hooks
        if ($LASTEXITCODE -ne 0) { throw 'The source does not match the paired Pinloom reader.' }
        & git -C $source apply --no-index --whitespace=nowarn $hooks
        if ($LASTEXITCODE -ne 0) { throw 'Could not apply the DeskGrid reader integration.' }
    }
} finally {
    $env:GIT_CEILING_DIRECTORIES = $previousCeiling
}
foreach ($name in @('PinloomDeskGrid.cpp','PinloomDeskGrid.h')) {
    $inputPath = Join-Path $PSScriptRoot "deskgrid\$name"
    $outputPath = Join-Path $source "src\$name"
    if (!(Test-Path -LiteralPath $outputPath) -or (Get-FileHash $inputPath).Hash -ne (Get-FileHash $outputPath).Hash) {
        Copy-Item -LiteralPath $inputPath -Destination $outputPath -Force
    }
}
$compiler = Join-Path $source 'scripts\pinloom-build.ps1'
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'Compile-Reader.ps1') -Destination $compiler -Force
& $compiler -ToolsRoot $ToolsRoot -Jobs $Jobs -SkipReferences:$SkipReferences
exit $LASTEXITCODE
