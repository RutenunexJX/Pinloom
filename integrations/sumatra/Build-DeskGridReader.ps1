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
# Keep Git from finding the enclosing Pinloom checkout when patching the isolated source.
$previousCeiling = $env:GIT_CEILING_DIRECTORIES
try {
    $env:GIT_CEILING_DIRECTORIES = $build
    foreach ($name in @('deskgrid\reader-hooks.patch', 'reader-profile.patch', 'reader-search.patch')) {
        $patch = Join-Path $PSScriptRoot $name
        & git -C $source apply --no-index --reverse --check --whitespace=nowarn $patch 2>$null
        if ($LASTEXITCODE -eq 0) { continue }
        & git -C $source apply --no-index --check --whitespace=nowarn $patch
        if ($LASTEXITCODE -ne 0) { throw "The paired reader source does not match $name." }
        & git -C $source apply --no-index --whitespace=nowarn $patch
        if ($LASTEXITCODE -ne 0) { throw "Could not apply reader integration $name." }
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
