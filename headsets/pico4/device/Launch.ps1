$ErrorActionPreference='Stop'
function Invoke-PicoAdb {
    $out = & (Join-Path $env:P4FOLDER 'adb.exe') @args
    if ($LASTEXITCODE -ne 0) { throw "ADB command failed (exit $LASTEXITCODE)" }
    return $out
}
function Invoke-PicoRoot([string]$cmd) {
    Invoke-PicoAdb shell "su -c '$cmd'"
}
$dir='/data/adb/lhsync-pico4'
function Stop-PicoDaemon {
    $ids=Invoke-PicoRoot 'pidof p4daemon || true'
    if ($ids) {
        foreach ($id in ($ids -split ' ')) {
            if ($id -match '^\d+$' -and (Invoke-PicoRoot "readlink /proc/$id/exe") -in @("$dir/p4daemon","$dir/p4previous")) {
                Invoke-PicoRoot "kill -TERM $id"
                Start-Sleep -Seconds 2
            }
        }
    }
}
if ($env:P4MODE -eq 'Stop') {
    Stop-PicoDaemon
    Write-Host 'LHSync headset service stopped.'
    return
}
Write-Output 'LH_STAGE=wifi'
$addr=Invoke-PicoAdb shell ip -o -4 addr show wlan0
if ($addr -notmatch 'inet ([0-9.]+)/') { throw 'Connect the headset to Wi-Fi.' }
$ip=[Net.IPAddress]::Parse($Matches[1])
$udp=New-Object Net.Sockets.UdpClient
try {
    $udp.Connect($ip,47281)
    $pc=$udp.Client.LocalEndPoint.Address.IPAddressToString
} finally { $udp.Close() }
Write-Host "PICO $ip / PC $pc"
if ($env:P4MODE -eq 'Install') {
    if (Get-Process vrserver -ErrorAction SilentlyContinue) {throw 'Close SteamVR before reinstalling.'}
    Write-Output 'LH_STAGE=magisk'
    Invoke-PicoRoot 'test "$(id -u)" = 0 && magisk -v && test -d /data/adb/modules'
    Write-Output 'LH_STAGE=library'
    try { Invoke-PicoRoot 'test -r /system/lib64/libtrackingclient.pxr.so' }
    catch { throw 'PXR camera library unavailable.' }
    $probe="$dir/probe-$([guid]::NewGuid().ToString('N'))"
    Invoke-PicoRoot "umask 077; mkdir -p $dir && chmod 700 $dir && mkdir $probe"
    try {
    Write-Output 'LH_STAGE=copy'
    foreach ($file in 'p4daemon','p4reader') {
        $path=Join-Path $env:P4FOLDER $file
        $expected=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
        $tmp="/data/local/tmp/lhsync-$file-$([Guid]::NewGuid().ToString('N'))"
        Invoke-PicoAdb push $path $tmp
        try { Invoke-PicoRoot "cp $tmp $probe/$file && chmod 700 $probe/$file" }
        finally { Invoke-PicoAdb shell "rm -f $tmp" }
        $actual=Invoke-PicoRoot "sha256sum $probe/$file"
        if ($actual.Split(' ')[0] -ne $expected) { throw 'File verification failed.' }
    }
    # Validate on the device before stopping or replacing an existing service.
    Write-Output 'LH_STAGE=optics'
    try { Invoke-PicoRoot "cd $probe && ./p4daemon --check" }
    catch { throw 'Incompatible PXR camera calibration.' }
    try {
        Write-Output 'LH_STAGE=frames'
        $frames=Invoke-PicoRoot "cd $probe && timeout 12 ./p4reader --probe"
        foreach($camera in 0..3) {
            if (@($frames -match "^F $camera [0-9]+ [0-9]+ ").Count -lt 2) { throw 'Missing frames' }
        }
    } catch { throw 'No live frames from all four PXR cameras. Wake the headset and retry.' }
    Write-Output 'LH_STAGE=restart'
    Stop-PicoDaemon
    Invoke-PicoRoot "cd $dir && mv $probe/p4reader p4reader && mv $probe/p4daemon p4daemon"
    } finally { Invoke-PicoRoot "rm -f $probe/p4reader $probe/p4daemon && rmdir $probe" }
}
Invoke-PicoRoot "cd $dir && ./p4daemon --check"
$ids=Invoke-PicoRoot 'pidof p4daemon || true'
if (!$ids) {
    Invoke-PicoRoot "cd $dir && (nohup ./p4daemon $pc >daemon.log 2>&1 </dev/null &)"
    Start-Sleep -Seconds 1
}
Write-Output 'LH_STAGE=network'
$client=New-Object Net.Sockets.TcpClient
try {
    if (!$client.ConnectAsync($ip,47280).Wait(3000)) {throw 'Connection timed out.'}
    $client.ReceiveTimeout=3000
    $stream=New-Object IO.StreamReader($client.GetStream())
    if ($stream.ReadLine() -notmatch '^H QuestLHSync 1 ' -or $stream.ReadLine() -notmatch '^C [1-9]\d* pico4\.json(?:\s|$)') {
        throw 'No PICO camera link. Run Stop then Start if the PC address changed.'
    }
} finally { $client.Close() }
$base=Join-Path $env:LOCALAPPDATA 'LHSync'
[IO.Directory]::CreateDirectory($base) | Out-Null
$settings=Join-Path $base 'settings.json'
if (!(Test-Path -LiteralPath $settings)) {
    [IO.File]::WriteAllText($settings,('{"version":1,"hosts":["'+$ip+'"]}'))
} elseif ((Get-Content $settings -Raw | ConvertFrom-Json).hosts -notcontains "$ip") {
    Write-Host "Add $ip to LHSync headset addresses if discovery fails."
}
Write-Host 'PICO camera service ready. Start SteamVR via PICO Connect.'


if ($env:P4MODE -eq 'Install') {
    Write-Output 'LH_STAGE=autostart'
    $module='/data/adb/modules/lhsync_pico4'
    Invoke-PicoRoot "test -d /data/adb/modules"
    $stage="/data/adb/lhsync-pico4/autostart-$([guid]::NewGuid().ToString('N'))"
    Invoke-PicoRoot "mkdir -m 755 $stage"
    foreach ($name in 'service.sh','module.prop') {
        $src=Join-Path $env:P4FOLDER $name
        $tmp="/data/local/tmp/lhsync-$([guid]::NewGuid().ToString('N'))"
        Invoke-PicoAdb push $src $tmp
        Invoke-PicoRoot "cp $tmp $stage/$name"
        Invoke-PicoAdb shell "rm -f $tmp"
        $sum=Invoke-PicoRoot "sha256sum $stage/$name"
        if ($sum.Split(' ')[0] -ne (Get-FileHash $src).Hash) {throw 'Module verification failed'}
    }
    Invoke-PicoRoot "cd $stage && echo $pc > pc-ip.txt && chmod 755 service.sh && chmod 644 module.prop pc-ip.txt && mkdir -p $module && mv service.sh module.prop pc-ip.txt $module/ && rmdir $stage"
    Write-Host 'Wi-Fi autostart installed. Disable or remove via Magisk.'
}
