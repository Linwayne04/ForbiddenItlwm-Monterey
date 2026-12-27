#!/usr/bin/env python3
import os, pathlib, shutil, subprocess

R = pathlib.Path(__file__).resolve().parent
SDK = pathlib.Path(os.environ["MONTEREY_SDK"]) / "Headers"
LILU = pathlib.Path(os.environ["MONTEREY_LILU"])
OBJ = R.parent / "build" / "bt-obj"
OBJ.mkdir(parents=True, exist_ok=True)

info_cpp = OBJ / "_kmod_info.cpp"
info_cpp.write_text('''#include <mach/mach_types.h>
#include <mach/kmod.h>
extern "C" {
extern kern_return_t _start(kmod_info_t *, void *);
extern kern_return_t _stop(kmod_info_t *, void *);
extern kern_return_t BT7265AirDropAdv_kern_start(kmod_info_t *, void *);
extern kern_return_t BT7265AirDropAdv_kern_stop(kmod_info_t *, void *);
KMOD_EXPLICIT_DECL(local.wayne.BT7265AirDropAdv, "1.0.6", _start, _stop)
__attribute__((visibility("hidden"))) kmod_start_func_t *_realmain = BT7265AirDropAdv_kern_start;
__attribute__((visibility("hidden"))) kmod_stop_func_t *_antimain = BT7265AirDropAdv_kern_stop;
__attribute__((visibility("hidden"))) int _kext_apple_cc = __APPLE_CC__;
}
''')

cxx_flags = [
    "xcrun", "clang", "-arch", "x86_64", "-O2", "-g0",
    "-mmacosx-version-min=12.0",
    "-mkernel", "-nostdinc", "-fno-builtin", "-fno-common",
    "-x", "c++", "-std=gnu++14", "-fapple-kext", "-fno-exceptions", "-fno-rtti",
    "-fstack-protector-strong",
    "-DKERNEL", "-DKERNEL_PRIVATE", "-DDRIVER_PRIVATE", "-DAPPLE", "-DNeXT",
    "-DLILU_KEXTPATCH_SUPPORT=1",
    "-DPRODUCT_NAME=BT7265AirDropAdv",
    "-DMODULE_VERSION=1.0.6",
    "-DMODULE_SHORT=bt7265adv",
    "-DMODULE_LONG=BT7265AirDropAdv",
    f"-I{LILU}",
    f"-I{SDK}",
    "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-inconsistent-missing-override",
    "-Wno-deprecated-register", "-Wno-mismatched-tags",
]

sources = [
    R / "BT7265AirDropAdv.cpp",
    LILU / "Library" / "plugin_start.cpp",
    info_cpp,
]

objs = []
for s in sources:
    o = OBJ / (s.stem + ".o")
    subprocess.run(cxx_flags + ["-c", str(s), "-o", str(o)], check=True)
    objs.append(str(o))

kext = R.parent / "build" / "BT7265AirDropAdv.kext" / "Contents"
(kext / "MacOS").mkdir(parents=True, exist_ok=True)
shutil.copyfile(R / "Info.plist", kext / "Info.plist")

out_bin = kext / "MacOS" / "BT7265AirDropAdv"
link_cmd = [
    "xcrun", "clang", "-arch", "x86_64", "-mmacosx-version-min=12.0",
    "-Xlinker", "-kext", "-nostdlib",
    "-Xlinker", "-undefined", "-Xlinker", "dynamic_lookup",
    "-o", str(out_bin),
    *objs,
    "-lkmodc++", "-lkmod", "-lcc_kext",
]
subprocess.run(link_cmd, check=True)
print("Built:", out_bin, out_bin.stat().st_size, "bytes")
