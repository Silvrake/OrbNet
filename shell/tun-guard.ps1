# Embedded in the elevated desktop shell. Keep this process alive independently
# so it can restore the active interface setting when the daemon exits.
$ErrorActionPreference = 'Stop'
function Get-OrbLabel($zh, $en) { if ($orbEnglish) { return $en }; return $zh }
Add-Type -AssemblyName System.Windows.Forms
$api = "http://127.0.0.1:$orbPort/api/clash"

function Read-OrbStatus {
    Invoke-RestMethod "$api/status" -TimeoutSec 5
}

function Set-OrbTun([bool]$enabled) {
    $body = @{tun_enable = $enabled; temporary_tun = $true} | ConvertTo-Json -Compress
    Invoke-RestMethod "$api/settings" -Method Post -ContentType application/json -Body $body -TimeoutSec 15
}

function Get-OrbUplink {
    $route = Find-NetRoute -RemoteIPAddress 1.1.1.1 | Where-Object { $_.DestinationPrefix }
    if (@($route).Count -ne 1) { throw (Get-OrbLabel '无法确定唯一的 IPv4 出口。' "No unique IPv4 uplink found.") }
    $nic = Get-NetAdapter -InterfaceIndex $route.InterfaceIndex
    if (!$nic.HardwareInterface -or $nic.Status -ne 'Up') { throw (Get-OrbLabel '当前出口不是已连接的物理网卡。' "The uplink is not a connected physical adapter.") }
    return $nic
}

function Restore-OrbForwarding($guid) {
    for ($attempt = 0; $attempt -lt 5; $attempt++) {
        try {
            $adapter = Get-NetAdapter -IncludeHidden | Where-Object InterfaceGuid -eq $guid
            if (@($adapter).Count -ne 1) { throw (Get-OrbLabel '原出口网卡不可用。' "Original uplink unavailable.") }
            $idx = $adapter.ifIndex
            Set-NetIPInterface -InterfaceIndex $idx -AddressFamily IPv4 -PolicyStore ActiveStore -Forwarding Enabled
            if ((Get-NetIPInterface -InterfaceIndex $idx -AddressFamily IPv4).Forwarding -eq 'Enabled') { return }
        } catch {
            if ($attempt -eq 4) { throw }
        }
        Start-Sleep -Seconds 1
    }
    throw (Get-OrbLabel '恢复 IPv4 转发失败。' "Failed to restore IPv4 forwarding.")
}

function Start-OrbGuard {
    $state = Read-OrbStatus
    if (!$state.running -or $state.tun_enable -or $state.tun_actual -ne 0) {
        throw (Get-OrbLabel '请先启动 Clash 内核，确认 TUN 已关闭后再试。' "Start Clash and turn off TUN before retrying.")
    }
    $core = Get-Process -Id $state.pid
    if ($core.ProcessName -ne 'clash-core') { throw (Get-OrbLabel '无法确认当前内核。' "Cannot verify the running core.") }
    $adapter = Get-OrbUplink
    $idx = $adapter.ifIndex
    if ((Get-NetIPInterface -InterfaceIndex $idx -AddressFamily IPv4).Forwarding -ne 'Enabled') {
        throw (Get-OrbLabel '物理出口已关闭 IPv4 转发，请使用主界面的普通 TUN 开关。' "IPv4 forwarding is already off. Use the normal TUN switch.")
    }
    $prompt = (Get-OrbLabel "本次 TUN 运行期间会暂停「$($adapter.Name)」的 IPv4 转发，可能中断共享上网。关闭 TUN 或自动回退后恢复。继续吗？" "TUN will pause IPv4 forwarding on $($adapter.Name). This may interrupt connection sharing until TUN stops or rolls back. Continue?")
    if ([Windows.Forms.MessageBox]::Show($prompt, (Get-OrbLabel 'OrbNet 防回环' "OrbNet loop prevention"), 'YesNo', 'Warning') -ne 'Yes') { return }
    $current = Read-OrbStatus
    if ($core.HasExited -or $current.pid -ne $state.pid -or $current.tun_enable -or $current.tun_actual -ne 0 -or
        (Get-OrbUplink).InterfaceGuid -ne $adapter.InterfaceGuid -or
        (Get-NetIPInterface -InterfaceIndex $idx -AddressFamily IPv4).Forwarding -ne 'Enabled') {
        throw (Get-OrbLabel '网络或内核状态已变化，请重试。' "Network or core status changed. Retry.")
    }
    $requested = $false
    try {
        Set-NetIPInterface -InterfaceIndex $idx -AddressFamily IPv4 -PolicyStore ActiveStore -Forwarding Disabled
        if ((Get-NetIPInterface -InterfaceIndex $idx -AddressFamily IPv4).Forwarding -ne 'Disabled') {
            throw (Get-OrbLabel '无法暂停转发。' "Failed to pause forwarding.")
        }
        $requested = $true
        $result = Set-OrbTun $true
        if (!$result.ok -or !$result.tun_enable) { throw (Get-OrbLabel '开启 TUN 失败。' "Failed to enable TUN.") }
        $started = Get-Date
        $confirmed = $false
        while (!$core.WaitForExit(1000)) {
            $current = Read-OrbStatus
            if (!$current.running -or !$current.tun_enable -or $current.pid -ne $state.pid) { return }
            if ($current.tun_actual -eq 1) { $confirmed = $true }
            if (!$confirmed -and ((Get-Date) - $started).TotalSeconds -gt 45) { throw (Get-OrbLabel 'TUN 启动超时。' "TUN startup timed out.") }
        }
    } catch {
        if ($requested -and !$core.HasExited) {
            try { Set-OrbTun $false | Out-Null } catch { Write-Warning (Get-OrbLabel '无法确认 TUN 已关闭。' "Cannot confirm TUN is off.") }
        }
        throw
    } finally {
        Restore-OrbForwarding $adapter.InterfaceGuid
    }
}

try {
    Start-OrbGuard
} catch {
    [Windows.Forms.MessageBox]::Show($_.Exception.Message, (Get-OrbLabel 'OrbNet 防回环' "OrbNet loop prevention"), 'OK', 'Warning') | Out-Null
}
