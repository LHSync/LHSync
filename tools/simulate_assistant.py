"""Use the optics from a local PICO recording, but only synthetic poses and rooms."""
from pathlib import Path
import sys, tempfile, subprocess, json

sys.path.insert(0,str(Path('tests/scenarios').resolve()))
import scenarios as sc

def main():
    with open(sys.argv[1],'rb') as f:
        for i in range(100):
            line=f.readline()
            if b' C ' in line and b'lhsync_rig' in line:
                rig=json.loads(f.read(int(line.split()[2])))
                break
        else: raise ValueError('Missing rig')
    assert rig['headset']['codename']=='PICOA8110'
    sim=Path('build/windows/bin/Release/lhsync_sim.exe').resolve()
    with tempfile.TemporaryDirectory() as work:
        d=Path(work)
        (d/'rig.json').write_text(json.dumps(rig))
        for generation in (1,2):
            for count in (2,3,4):
                name=f'lh{generation}-{count}'
                case=sc.base(name,'PICO 4 test',150)
                case['rig']='rig.json'
                if '--no-tracker' not in sys.argv:
                    case['worn']=[sc.TRACKER]
                case['source']=dict(origin='openhouse',room='sim',held=True,settled=True)
                positions=[sc.S1,sc.S2,(2.3,2.1,-2.0),(-2.2,2.2,1.9)]
                case['stations']=[sc.station(i+1,p,channel=i+1 if generation==2 else 0,generation=generation)
                                  for i,p in enumerate(positions[:count])]
                (d/'case.json').write_text(json.dumps(case))
                subprocess.run([sim,'--scenario','case.json','--metrics','metrics.json'],cwd=d,check=True)
                data=json.loads((d/'metrics.json').read_text())
                print(name,data['state_end'],data['first_lock_s'],data['error_end_cm'],flush=True)
                if data['first_lock_s'] is None: print(data)
if __name__=='__main__': main()
