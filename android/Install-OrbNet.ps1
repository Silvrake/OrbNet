param([string]$Serial, [string]$Adb)
$ErrorActionPreference = 'Stop'
if (!$Adb) {
    $Adb = if (Test-Path -LiteralPath "$PSScriptRoot/adb.exe") {
        "$PSScriptRoot/adb.exe"
    } elseif ($env:LOCALAPPDATA -and (Test-Path -LiteralPath "$env:LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe")) {
        "$env:LOCALAPPDATA/Android/Sdk/platform-tools/adb.exe"
    } else {
        (Get-Command adb.exe -CommandType Application).Source
    }
}
$apk = Join-Path $PSScriptRoot 'OrbNet-Android-arm64-debug.apk'
$expected = (Get-Content -LiteralPath "$apk.sha256" -Raw).Split(' ')[0]
if ((Get-FileHash -LiteralPath $apk -Algorithm SHA256).Hash -ne $expected) { throw "Checksum mismatch: $apk" }
$target = @()
if ($Serial) { $target = @('-s',$Serial) }
& $Adb @target install -r $apk
if ($LASTEXITCODE -ne 0) { throw "Install failed. Check ADB and confirm installation on the phone." }
