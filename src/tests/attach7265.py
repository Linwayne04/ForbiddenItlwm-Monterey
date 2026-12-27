"""Compile the actual option selection from attach() with mocked PCI, timer and flags."""
import subprocess,tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1]
s=(root/'itlwm/hal_iwm/ItlIwm.cpp').read_text()
block=s[s.index('    const bool is7265'):s.index('            awdlAwSyncSched = {};')]
code=r'''
#include "IwmAWDLPolicy.hpp"
#include <cassert>
#include <cstring>
#include <cstdlib>
#include <cstdio>
enum {kIOPCIConfigDeviceID=2,kIOPCIConfigVendorID=0,IWM_DEVICE_FAMILY_7000=7,
      IWM_DEVICE_FAMILY_8000=8,IWM_DEVICE_FAMILY_9000=9};
#define isset(x,y) (x)
#define task_set(...) ((void)0)
#define timeout_set(...) ((void)0)
struct Mock {
    bool request,extras;
    int configRead16(int off){return off?0x095b:0x8086;}
    bool PE_parse_boot_argn(const char *name,void*,size_t){
        return !strcmp(name,"-itl7265rx")?request:extras;
    }
    Mock *getController(){return this;}
    template<class T> void setProperty(const char*,T){}
    struct {
        int sc_device_family=7;
        bool sc_mqrx_supported=false,sc_enabled_capa=true,sc_nswq=true;
        const char *sc_fwname="iwm-7265-17",*sc_fwver="17.3216344376.0";
    } com;
    bool awdlEnabled=false,awdlForceMode=false,awdlDeviceMatch,awdlFirmwareMatch,
         awdlTxEnabled=false,awdlRocEnabled=false,awdlRocTxEnabled=false,
         awdlStandaloneEnabled=false,awdlAwSyncEnabled,awdlStallRecoverEnabled,
         apGoProbe2=false,apGoProbe3=false,awdlDataRxPromiscEnabled=false,
         awdlRocPlanEnabled,awdlRocRate24,awdlRxSampleEnabled,awdlRate54,
         awdlBaEnabled,awdlHtEnabled,awdlMimo2x2,awdlTxVo;
    unsigned awdlTxopUS=0,apMacType=0;
    void run(){
        int argument=0;
        auto device=this;
        auto awdlTimer=this;
''' + block + r'''
        }
    }
    }
};
int main(){
    for(unsigned n=0;n<32;n++){
        Mock m{};
        m.request=n&1; m.extras=n&2;
        m.com.sc_enabled_capa=n&4; m.com.sc_nswq=n&8;
        if(n&16)m.com.sc_fwver="17.0.0";
        m.run();
        assert(m.awdlEnabled==(n==13||n==15));
        assert(!m.awdlForceMode&&!m.awdlTxEnabled&&!m.awdlRocEnabled&&!m.awdlRocTxEnabled);
        assert(!m.awdlStandaloneEnabled&&!m.awdlDataRxPromiscEnabled&&!m.apGoProbe2&&!m.apGoProbe3);
    }
    puts("7265 attach option selection passed (32 mocked combinations)");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    out=Path(tmp)/'attach'
    subprocess.run(['xcrun','clang++','-std=c++14','-I'+str(root/'include'),'-fsanitize=address,undefined','-fno-sanitize-recover=all','-x','c++','-','-o',out],input=code,text=True,check=True)
    subprocess.run([out],check=True)
