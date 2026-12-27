"""Compare linked x86_64 KEXT vtables against the on-disk Monterey legacy stack."""
import re,struct,subprocess,sys
from pathlib import Path
def run(*args):
    return subprocess.check_output(args,text=True)
def tables(path,classes):
    blob=Path(path).read_bytes()
    assert blob[:4]==bytes.fromhex('cffaedfe')
    seg=re.search(r'segname __DATA\s+vmaddr (\w+)\s+vmsize \w+\s+fileoff (\d+)',run('otool','-l',path))
    shift=int(seg[2])-int(seg[1],16)
    names={};addrs={}
    for line in run('nm','-n',path).splitlines():
        m=re.match(r'^([a-f0-9]+) . (\S+)$',line)
        if m:
            addr=int(m[1],16)
            names[addr]=m[2];addrs[m[2]]=addr
    rel={}
    for line in run('otool','-rv',path).splitlines():
        a=line.split()
        if len(a)==7 and a[3]=='True' and a[4]=='UNSIGND':
            rel[int(a[0],16)]=a[-1]
    for cls in classes:
        tag=str(len(cls))+cls
        start=addrs['__ZTV'+tag]+16
        end=addrs['__ZTVN'+tag+'9MetaClassE']
        assert 0<end-start<8192
        assert struct.unpack_from('<Q',blob,end-8+shift)[0]==0,f'expected offset-to-top 0 before MetaClass for {cls}'
        yield [rel.get(i) or names.get(struct.unpack_from('<Q',blob,i+shift)[0],'<unknown>') for i in range(start,end-8,8)]
def decode(seq):
    out=subprocess.check_output(['c++filt','-_'],input='\n'.join(seq)+'\n',text=True).splitlines()
    assert len(out)==len(seq)
    return [s.split('::',1)[-1] for s in out]
native='/System/Library/Extensions/IO80211FamilyLegacy.kext/Contents/MacOS/IO80211FamilyLegacy'
assert run('sw_vers','-buildVersion').strip()=='21H1320'
parents=['IO80211Controller','IO80211Interface']
children=['AirportItlwm','AirportItlwmInterface']
errors=0
for cls,a,b in zip(children,tables(native,parents),tables(sys.argv[1],children)):
    mismatches=[]
    for i,(x,y) in enumerate(zip(decode(a),decode(b))):
        if x==y and x!='<unknown>':continue
        if i<2 and x.startswith('~') and y.startswith('~'):continue
        mismatches.append((i,x,y))
    errors+=abs(len(a)-len(b))+len(mismatches)
    print(cls,'native',len(a),'driver',len(b),'mismatches',len(mismatches))
    for item in mismatches[:8]:print(item)
imports=set(run('nm','-u',sys.argv[1]).split())
exports={s.split()[-1] for s in run('nm','-gU',native).splitlines() if s.strip()}
wifi={s for s in imports if 'IO80211' in s}
print('IO80211 imports',len(wifi),'missing',sorted(wifi-exports))
sys.exit(bool(errors or not wifi or wifi-exports))
