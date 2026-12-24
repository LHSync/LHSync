#!/system/bin/sh
# LHSync PXR cameras. No system mounts and no ADB dependency at boot.
MODDIR=${0%/*}
cd /data/adb/lhsync-pico4 || exit 1
umask 077
[ ! -f "$MODDIR/disable" ] && [ ! -f "$MODDIR/remove" ] || exit 0
[ -r /system/lib64/libtrackingclient.pxr.so ] || exit 1
[ -x ./p4daemon ] && [ -x ./p4reader ] || exit 1
PC=$(cat "$MODDIR/pc-ip.txt") || exit 1
case "$PC" in ''|*[!0-9.]*) exit 1 ;; esac
i=0
while [ "$(getprop sys.boot_completed)" != 1 ]; do
  [ "$i" -lt 180 ] || exit 1
  sleep 2
  i=$((i+1))
done
./p4daemon --check >boot.log 2>&1 || exit 1
if pidof p4daemon >/dev/null 2>&1; then
  echo "LHSync already active" >>boot.log
  exit 0
fi
nohup ./p4daemon "$PC" >daemon.log 2>&1 </dev/null &
daemon=$!
sleep 2
if kill -0 "$daemon" 2>/dev/null; then
  echo "LHSync started" >>boot.log
else
  echo "LHSync failed to start, see daemon.log" >>boot.log
  exit 1
fi
