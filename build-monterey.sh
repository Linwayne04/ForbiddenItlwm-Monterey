#!/bin/sh
# Build both drivers without installing them or mounting the EFI partition.
set -eu
cd "$(dirname "$0")"
mkdir -p build

fetch_source() {
    project=$1
    revision=$2
    digest=$3
    archive="build/$project.tar.gz"
    if [ ! -f "$archive" ]; then
        curl -fLsS --retry 3 "https://codeload.github.com/acidanthera/$project/tar.gz/$revision" -o "$archive.part"
        mv "$archive.part" "$archive"
    fi
    if [ "$(shasum -a 256 "$archive" | awk '{print $1}')" != "$digest" ]; then
        echo "Unexpected SHA-256 for $archive. Check the archive before retrying." >&2
        exit 1
    fi
    tar -xzf "$archive" -C build
}

sdk=3f750085caa17ec3a7880f11c11bf4f48cd6a164
lilu=e4748cc081bf060302c7d3c44a643ce1d11b7e1d
fetch_source MacKernelSDK "$sdk" 8931e622b6d16a7052cb2c2dabe16be06963a34b747f19e6cda2bbe8bc7e2557
fetch_source Lilu "$lilu" 62c40578dc3eac1b39f1def5ecc0e1f81caa425034cfa061723e57c648dace85

export MONTEREY_SDK="$PWD/build/MacKernelSDK-$sdk"
export MONTEREY_LILU="$PWD/build/Lilu-$lilu/Lilu"
python3 src/tools/build.py --target monterey --out "$PWD/build" -j "${JOBS:-4}"
python3 BT7265AirDropAdv/build.py
plutil -lint build/*.kext/Contents/Info.plist
if [ "$(sw_vers -buildVersion)" = 21H1320 ]; then
    python3 src/tools/abi/monterey.py build/Monterey7265Probe.kext/Contents/MacOS/Monterey7265Probe
fi
