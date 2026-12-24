"""Compare angular speeds only. Usage: turn_compare.py adb remote_probe [--check]."""
import math
import subprocess
import sys
import threading
import time
import numpy as np
import openvr as vr

clock = time.perf_counter


def sync(proc, count=32):
    samples = []
    for _ in range(count):
        a = clock()
        proc.stdin.write(b'p')
        proc.stdin.flush()
        msg = proc.stdout.readline().split()
        b = clock()
        if len(msg) != 2 or msg[0] != b'P':
            raise RuntimeError('clock sync failed')
        stamp = int(msg[1]) * 1e-9
        samples.append((b-a, stamp, (a+b)/2-stamp))
    return np.median(sorted(samples)[:7], axis=0)


def receive(proc, gyro, ended):
    for line in proc.stdout:
        parts = line.split()
        if parts == [b'END']:
            ended.set()
            return
        if len(parts) == 3 and parts[0] == b'G':
            gyro.append((int(parts[1])*1e-9, math.degrees(math.sqrt(float(parts[2])))))


def read_hmd(v, worker):
    last, last_t, travel = None, 0, 0
    data = []
    bad = jumps = 0
    deadline = clock()+23
    while worker.is_alive() and clock() < deadline:
        start = clock()
        p = v.getDeviceToAbsoluteTrackingPose(vr.TrackingUniverseRawAndUncalibrated, 0, 1)[0]
        now = (clock()+start)/2
        if p.bPoseIsValid and p.bDeviceIsConnected:
            # Only retain the previous orientation to derive unsigned speed.
            r = np.array(p.mDeviceToAbsoluteTracking.m, dtype=float)[:, :3].copy()
            if last is not None and now-last_t < .05:
                d = r @ last.T
                a = math.degrees(math.atan2(math.hypot(d[2,1]-d[1,2], d[0,2]-d[2,0],
                                                      d[1,0]-d[0,1]), d.trace()-1))
                if a < 45:
                    travel += a
                else:
                    jumps += 1
            last, last_t = r, now
            data.append((now, travel, math.degrees(math.hypot(*p.vAngularVelocity.v))))
        else:
            bad += 1
            last = None
        time.sleep(.003)
    print('SteamVR valid',len(data),'invalid',bad,'jumps',jumps)
    return data


def compare(t, x, y, label):
    print(label, 'std=%.2f p95=%.2f deg/s' % (np.std(y), np.percentile(y,95)))
    for i, block in enumerate([np.arange(len(t)), *np.array_split(np.arange(len(t)),3)]):
        idx = block[(block >= 24) & (block < len(t)-24)]
        a = x[idx]
        if min(np.std(a),np.std(y[idx])) < 2:
            print(i, 'insufficient motion')
            continue
        def score(ms):
            b = np.interp(t[idx]+ms/1000, t, y)
            return np.corrcoef(a,b)[0,1], np.mean(np.abs(a-b))
        metrics = np.array([score(ms) for ms in range(-120,121)])
        k = np.nanargmax(metrics[:,0])
        print('%d lag=%+d ms corr=%.4f -> %.4f MAE=%.2f -> %.2f deg/s' %
              (i,k-120,metrics[120,0],metrics[k,0],metrics[120,1],metrics[k,1]))


def report(before, after, gyro, hmd):
    print('USB fast median RTT ms %.3f %.3f offset change ms %.3f' %
          (before[0]*1000,after[0]*1000,(after[2]-before[2])*1000))
    if min(len(gyro),len(hmd)) < 100:
        raise RuntimeError('not enough samples')
    g, speed = np.array(gyro).T
    h, arc, velocity = np.array(hmd).T
    g += np.interp(g, [before[1],after[1]], [before[2],after[2]])
    print('gyro count', len(g), 'max gaps gyro/VR ms %.2f %.2f' %
          (np.max(np.diff(g))*1000,np.max(np.diff(h))*1000))
    t = np.arange(max(g[0],h[0])+.04, min(g[-1],h[-1])-.04,.005)
    if len(t)<800:
        raise RuntimeError('overlap <4 s')
    def avg(ts, values):
        return np.mean([np.interp(t+dt,ts,values) for dt in np.arange(-.0225,.023,.005)],axis=0)
    x = avg(g,speed)
    print('overlap %.2fs gyro std=%.2f p95=%.2f deg/s' % (t[-1]-t[0],np.std(x),np.percentile(x,95)))
    # Positive lag: a later SteamVR reading matches an earlier gyro sample.
    compare(t,x,(np.interp(t+.025,h,arc)-np.interp(t-.025,h,arc))/.05,'pose derivative')
    compare(t,x,avg(h,velocity),'reported angular velocity')


def main():
    adb, remote = sys.argv[1:3]
    check = '--check' in sys.argv
    v = vr.init(vr.VRApplication_Background)
    try:
        with subprocess.Popen([adb,'shell','-T','timeout','6' if check else '36',remote],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                if proc.stdout.readline().strip()!=b'READY':
                    raise RuntimeError('probe not ready')
                if check:
                    print('test ping RTT ms',sync(proc,8)[0]*1000)
                    proc.stdin.write(b'q')
                    proc.stdin.flush()
                    print('check exit',proc.wait(timeout=5))
                    return
                gyro, ended = [], threading.Event()
                before = sync(proc)
                worker = threading.Thread(target=receive, args=(proc,gyro,ended), daemon=True)
                worker.start()
                hmd = read_hmd(v,worker)
                worker.join(1)
                if not ended.is_set():
                    raise RuntimeError('probe interrupted')
                after = sync(proc)
                if proc.wait(timeout=4):
                    raise RuntimeError('probe failed')
            finally:
                if proc.poll() is None:
                    proc.kill()
    finally:
        vr.shutdown()
    report(before,after,gyro,hmd)


if __name__ == '__main__':
    main()
