"""Read aggregate camera stream health via the LHSync link. No image or pose capture."""
import collections
import json
import socket
import statistics
import sys
import time

def main(host,seconds):
    data = {cam:[] for cam in range(4)}
    with socket.create_connection((host,47280),timeout=3) as sock, sock.makefile('rb') as f:
        if not f.readline(4096).startswith(b'H QuestLHSync 1 '):
            raise RuntimeError('No LHSync service')
        start=ping=time.monotonic()
        while time.monotonic()-start<seconds:
            if time.monotonic()>=ping:
                sock.sendall(('P 1 %d\n'%time.perf_counter_ns()).encode())
                ping=time.monotonic()+1
            row=f.readline(8192)
            if not row: break
            if row.startswith(b'C '):
                n=int(row.split()[1])
                if not 0<n<65536: raise ValueError('bad rig')
                rig=json.loads(f.read(n))
                for cam in rig['cameras']:
                    m=cam['head_from_camera']
                    print('cam',cam['id'],'axis xyz', [round(m[i],2) for i in [2,6,10]])
            if not row.startswith(b'F '): continue
            c,k,t,mean,n,*spots=map(int,row.split()[1:])
            if c not in data or n<0 or len(spots)!=4*n: continue
            peaks=[spots[j+3] for j in range(0,len(spots),4) if spots[j+2]<=400]
            data[c].append((t,k,mean/10,n,len(peaks),sum(p>=250 for p in peaks)))
    for c,rows in data.items():
        print('cam',c,'frames',len(rows))
        if len(rows)<2:continue
        ts,seq,mean,n,count,bright=zip(*rows)
        gaps=[(b-a)/1000 for a,b in zip(ts,ts[1:])]
        steps=collections.Counter(b-a for a,b in zip(seq,seq[1:]))
        print('fps %.2f median/max ms %.2f %.2f gaps>50ms %d seq_delta %s mean %.2f..%.2f spots %d small %d bright %d nonempty %d bright_frames %d' %
              (1e6*(len(rows)-1)/max(1,ts[-1]-ts[0]),statistics.median(gaps),max(gaps),sum(g>50 for g in gaps),steps.most_common(3),min(mean),max(mean),sum(n),sum(count),sum(bright),sum(x>0 for x in count),sum(x>0 for x in bright)))

if __name__=='__main__':
    main(sys.argv[1],int(sys.argv[2]))
