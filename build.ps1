$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build'
$sdk = Join-Path $build 'sdk'
$dist = Join-Path $PSScriptRoot 'dist'
foreach ($dir in $sdk, $dist) { [IO.Directory]::CreateDirectory($dir) | Out-Null }

# Download only the files listed in the SDK lock. A populated cache builds offline.
$lock = Get-Content (Join-Path $PSScriptRoot 'sdk-lock.json') -Raw | ConvertFrom-Json
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
foreach ($entry in $lock.files) {
    $file = Join-Path $sdk ([IO.Path]::GetFileName($entry.path))
    if ((Test-Path -LiteralPath $file) -and (Get-FileHash -LiteralPath $file).Hash -eq $entry.sha256) { continue }
    $url = "https://raw.githubusercontent.com/NVIDIA/DLSS/$($lock.commit)/$($entry.path)"
    $tmp = "$file.$([Guid]::NewGuid().ToString('N')).tmp"
    try {
        Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $tmp -TimeoutSec 90
        if ((Get-FileHash -LiteralPath $tmp).Hash -ne $entry.sha256) { throw "SDK checksum mismatch: $file" }
        Move-Item -LiteralPath $tmp -Destination $file -Force
    } finally { if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp } }
}

& (Join-Path $PSScriptRoot 'src/framegen/build.cmd')
if ($LASTEXITCODE) { throw 'Frame generator build failed' }
$worker = Join-Path $build 'FrameGen.exe'
$dll = Join-Path $sdk 'nvngx_dlssg.dll'
$hashes = Join-Path $build 'PayloadHashes.g.cs'
@"
namespace RTXQuickSwitch {
    internal static class PayloadHashes {
        internal const string Worker = "$((Get-FileHash $worker).Hash)";
        internal const string Dlss = "$((Get-FileHash $dll).Hash)";
    }
}
"@ | Set-Content $hashes -Encoding ASCII

$compiler = Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
$common = @('/nologo', '/platform:x64', '/optimize+', '/unsafe+', '/codepage:65001')
$src = Join-Path $PSScriptRoot 'src'
$shared = @("$src\Language.cs", "$src\NvidiaVsr.cs", "$src\Switch.cs")
$resources = @("/resource:$worker,FrameGen.exe", "/resource:$dll,nvngx_dlssg.dll",
    "/resource:$PSScriptRoot\LICENSE,AppLicense", "/resource:$PSScriptRoot\licenses\VsrSwitcher-MIT.txt,VsrLicense",
    "/resource:$PSScriptRoot\licenses\NVIDIA-RTX-SDK.txt,NvidiaLicense")
$out = Join-Path $dist 'RTXQuickSwitch.exe'
& $compiler @common /target:winexe "/out:$out" /reference:System.Drawing.dll /reference:System.Windows.Forms.dll @resources @shared "$src\Tray.cs" "$src\FrameGeneration.cs" "$src\RuntimePayload.cs" $hashes
if ($LASTEXITCODE) { throw 'Tray build failed' }
& $compiler @common /target:exe "/out:$build\vsr.exe" @shared "$src\Cli.cs"
if ($LASTEXITCODE) { throw 'CLI build failed' }
Write-Output "Single-file release: $out"
