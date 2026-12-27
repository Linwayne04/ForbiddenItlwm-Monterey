"""Read-only local preflight. Does not establish ABI compatibility or radio operation."""
from pathlib import Path
import json, struct, subprocess, re
root=Path(__file__).resolve().parents[1]
def cmd(*args):
    return subprocess.check_output(args,text=True)
build=cmd('sw_vers','-buildVersion').strip()
print("OS build",build)
assert build=='21H1320'
reg=cmd('ioreg','-r','-n','pci8086,95b','-l','-w0')
assert '"device-id" = <5b090000>' in reg and '"IOModel" = "iwm-7265-17"' in reg
blob=(root/'itlwm/firmware/iwm-7265-17').read_bytes()
assert blob[:8]==b'\0\0\0\0IWL\n'
bits={29:0,30:0}
pos=88
release=None
while pos<len(blob):
    t,n=struct.unpack_from('<II',blob,pos)
    pos+=8
    assert pos+n<=len(blob)
    if t in bits:
        assert n==8
        idx,word=struct.unpack_from('<II',blob,pos)
        assert idx<16
        bits[t]|=word<<(32*idx)
    elif t==36:
        assert n==12
        release='%d.%d.%d'%struct.unpack_from('<III',blob,pos)
    pos+=(n+3)&~3
assert pos==len(blob) and release=='17.3216344376.0'
assert 'fw: '+release in cmd('system_profiler','SPAirPortDataType')
print('8086:095b, bundled and running firmware release', release)
flags=dict(DQA=bool(bits[30]&1<<12),HOTSPOT=bool(bits[30]&1<<18),
           ULTRA_HB=bool(bits[30]&1<<48),MCC_UPDATE=bool(bits[29]&1<<9))
print('Bundled TLV',flags)
assert flags['DQA'] and not flags['ULTRA_HB']
tables=json.loads((root/'tools/abi/native-vtables-22H730.json').read_text())
for name in ['IO80211FamilyLegacy','IO80211Family']:
    path='/System/Library/Extensions/'+name+'.kext/Contents/MacOS/'+name
    symbols=cmd('nm','-arch','x86_64','-n',path)
    for cls in ('IO80211Controller','IO80211InfraInterface','IO80211VirtualInterface'):
        tag=str(len(cls))+cls
        match=re.search(r'^([0-9a-f]+) S __ZTV'+tag+r'\n([0-9a-f]+) S __ZTVN'+tag+r'9MetaClassE$',symbols,re.M)
        assert match,cls
        span=(int(match[2],16)-int(match[1],16))//8-2
        print(name,cls,'estimated slot span',span,'Ventura entries',len(tables[cls]['entries']))
print('BLOCKED: no verified Monterey ABI. Symbol distances are estimates only.')
