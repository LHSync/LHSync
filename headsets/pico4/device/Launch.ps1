$ErrorActionPreference='Stop'
function Invoke-PicoAdb {
    $out = & adb.exe @args
    if ($LASTEXITCODE -ne 0) { throw "ADB command failed (exit $LASTEXITCODE)" }
    return $out
}
function Invoke-PicoRoot([string]$cmd) {
    Invoke-PicoAdb shell "su -c '$cmd'"
}
if ((Invoke-PicoAdb shell getprop ro.product.device).Trim() -ne 'PICOA8110' -or
    (Invoke-PicoAdb shell getprop ro.build.display.id).Trim() -ne '5.13.8') {
    throw 'Only PICOA8110 with PICO OS 5.13.8 is supported.'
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
    Invoke-PicoRoot "umask 077; mkdir -p $dir && chmod 700 $dir"
    foreach ($file in 'p4daemon','p4reader') {
        $path=Join-Path $env:P4FOLDER $file
        $expected=(Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
        $tmp="/data/local/tmp/lhsync-$file-$([Guid]::NewGuid().ToString('N'))"
        Invoke-PicoAdb push $path $tmp
        Invoke-PicoRoot "cp $tmp $dir/$file.new && chmod 700 $dir/$file.new"
        Invoke-PicoAdb shell "rm -f $tmp"
        $actual=Invoke-PicoRoot "sha256sum $dir/$file.new"
        if ($actual.Split(' ')[0] -ne $expected) { throw 'File verification failed.' }
    }
    Stop-PicoDaemon
    Invoke-PicoRoot "cd $dir && mv p4reader.new p4reader && mv p4daemon.new p4daemon"
}
Invoke-PicoRoot "cd $dir && ./p4daemon --check"
$ids=Invoke-PicoRoot 'pidof p4daemon || true'
if (!$ids) {
    Invoke-PicoRoot "cd $dir && (nohup ./p4daemon $pc >daemon.log 2>&1 </dev/null &)"
    Start-Sleep -Seconds 1
}
$client=New-Object Net.Sockets.TcpClient
try {
    if (!$client.ConnectAsync($ip,47280).Wait(3000)) {throw 'Connection timed out.'}
    $client.ReceiveTimeout=3000
    $stream=New-Object IO.StreamReader($client.GetStream())
    if ($stream.ReadLine() -notmatch '^H QuestLHSync 1 .*codename=PICOA8110' -or $stream.ReadLine() -notmatch '^C \d+ pico4.json') {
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
