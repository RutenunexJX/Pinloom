[CmdletBinding()]
param(
    [string]$PinloomDirectory,
    [string]$Package,
    [switch]$Unregister,
    [string]$InstallForSid,
    [string]$ExpectedSha256
)
$ErrorActionPreference = 'Stop'
if (!$PinloomDirectory) { $PinloomDirectory = $PSScriptRoot }
if (!$Package) { $Package = Join-Path $PSScriptRoot 'Pinloom.ExplorerMarks.msix' }
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$publisher = 'CN=Pinloom, OID.2.25.311729368913984317654407730594956997722=1'
$name = 'Pinloom.ExplorerMarks'
$key = 'HKCU:\Software\Pinloom\ExplorerMenu'
if ([Environment]::OSVersion.Version.Build -lt 22000) { throw 'The first-level Explorer menu requires Windows 11.' }
$cli = [IO.Path]::GetFullPath((Join-Path $PinloomDirectory 'pinloom_cli.exe'))
$registered = Get-AppxPackage -Name $name -Publisher $publisher
if ($Unregister) {
    $owner = (Get-ItemProperty -LiteralPath $key -ErrorAction SilentlyContinue).CliPath
    if ($owner -and $owner -ne $cli) { throw "The menu belongs to $owner. Unregister it from that package." }
    if ($registered) { Remove-AppxPackage -Package $registered.PackageFullName }
    if (Test-Path -LiteralPath $key) { Remove-ItemProperty -LiteralPath $key -Name CliPath -ErrorAction SilentlyContinue }
} else {
    if (!$InstallForSid -and !(Test-Path -LiteralPath $cli -PathType Leaf)) { throw "Cannot find $cli." }
    $msix = (Get-Item -LiteralPath $Package).FullName
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($msix)
    try {
        $manifest = $zip.GetEntry('AppxManifest.xml').Open()
        try { $xml = [xml]::new(); $xml.Load($manifest) } finally { $manifest.Dispose() }
        $id = $xml.Package.Identity
        if ($id.Name -cne $name -or $id.Publisher -cne $publisher) { throw 'Unexpected Explorer menu package identity.' }
        $blocks = $zip.GetEntry('AppxBlockMap.xml').Open()
        $sha = [Security.Cryptography.SHA256]::Create()
        try { $blockHash = [BitConverter]::ToString($sha.ComputeHash($blocks)).Replace('-', '') } finally { $blocks.Dispose(); $sha.Dispose() }
    } finally { $zip.Dispose() }
    if ($InstallForSid) {
        if ($identity.User.Value -ne $InstallForSid) { throw 'Approve installation with the same Windows account that will use the menu.' }
        if ((Get-FileHash -LiteralPath $msix).Hash -ne $ExpectedSha256) { throw 'The menu package changed before installation.' }
        Add-AppxPackage -Path $msix -AllowUnsigned
        return
    }
    $current = $registered -and $registered.Status -eq 'Ok' -and $registered.Version -eq [version]$id.Version
    if ($current -and (Get-FileHash -LiteralPath (Join-Path $registered.InstallLocation 'AppxBlockMap.xml')).Hash -ne $blockHash) {
        throw 'The installed menu has different contents at the same version. Increment the menu package version.'
    }
    if (!$current) {
        $admin = ([Security.Principal.WindowsPrincipal]$identity).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
        if ($admin) { Add-AppxPackage -Path $msix -AllowUnsigned }
        else {
            $powershell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
            $arguments = @('-NoProfile','-ExecutionPolicy','RemoteSigned','-File',('"' + $PSCommandPath + '"'),
                '-Package',('"' + $msix + '"'),'-InstallForSid',$identity.User.Value,'-ExpectedSha256',(Get-FileHash -LiteralPath $msix).Hash)
            $process = Start-Process -FilePath $powershell -ArgumentList $arguments -Verb RunAs -WindowStyle Hidden -Wait -PassThru
            if ($process.ExitCode) { throw "Windows did not install the Pinloom menu (exit $($process.ExitCode))." }
        }
    }
    $registered = Get-AppxPackage -Name $name -Publisher $publisher
    if (!$registered -or $registered.Status -ne 'Ok' -or $registered.Version -ne [version]$id.Version -or
        (Get-FileHash -LiteralPath (Join-Path $registered.InstallLocation 'AppxBlockMap.xml')).Hash -ne $blockHash) {
        throw 'Windows did not confirm the requested Explorer menu package.'
    }
    $null = New-Item -Path $key -Force
    $null = New-ItemProperty -LiteralPath $key -Name CliPath -Value $cli -PropertyType String -Force
    Write-Output "$($registered.PackageFullName) -> $cli"
}
if (!('PinloomExplorer.Notify' -as [type])) {
    Add-Type -Namespace PinloomExplorer -Name Notify -MemberDefinition '
        [System.Runtime.InteropServices.DllImport("shell32.dll")]
        public static extern void SHChangeNotify(int eventId, uint flags, System.IntPtr first, System.IntPtr second);'
}
[PinloomExplorer.Notify]::SHChangeNotify(0x08000000, 0x2000, [IntPtr]::Zero, [IntPtr]::Zero)
