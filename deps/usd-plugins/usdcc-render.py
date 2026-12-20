"""The build of the usdcc-render pack: usdcc Render's Hydra render delegate (hdUcr)
and Open Image Denoise 2.5.1 (CPU + Metal devices on macOS).

tools/build_usd_plugin.py calls build() when deps/usd-plugins/usdcc-render.json says
"hook": "usdcc-render.py". By then the usdcc-render checkout is at the pinned commit
and the pinned Open Image Denoise archive has been unpacked into ctx.places["oidn"].

1. Configure, build and install hdUcr with CMake against the OpenUSD install:
   - UCR_BUILD_CLI=OFF and BUILD_TESTING=OFF: Hydra plugin only.
   - UCR_METAL_KERNELS=SOURCE and UCR_BUILD_PIPELINE_ARCHIVE=OFF: embeds the Metal
     kernel source so CI needs no separate MetalToolchain download and ships no
     GPU-specific binary pipeline archive; kernels compile natively on first use.
   - Metal 4 / MetalFX 4 calls are guarded by @available(macOS 26.0, *) so hdUcr
     targets macOS 14.0+, loads cleanly on macOS 14/15 (falling back to CPU Embree),
     and runs Metal 4 on macOS 26+.
2. Copy Open Image Denoise's base library, core, CPU device and Metal device into
   plugin/usd/hdUcr/lib/ (never lib/, which in an installed pack is a link to usdcc's
   own libraries; never OIDN's bundled libtbb, so it shares OpenUSD's libtbb.12.dylib).
   Give each OIDN library @loader_path-relative rpaths so it loads from the pack and
   finds libtbb.12.dylib in the deploy's lib/.
"""

from __future__ import annotations

import os
from pathlib import Path

from _common import MACOS, copy_file, fail

OIDN_PARTS = (
    "OpenImageDenoise",
    "OpenImageDenoise_core",
    "OpenImageDenoise_device_cpu",
    "OpenImageDenoise_device_metal",
)


def build(ctx):
    if not MACOS:
        fail("The usdcc-render pack currently supports macos-arm64 only")

    run, work, usd, source, prefix = ctx.run, ctx.work, ctx.usd, ctx.source, ctx.prefix
    build_dir = work / "build"

    command = [
        "cmake", "-S", source, "-B", build_dir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_PREFIX_PATH={usd.as_posix()}",
        f"-DCMAKE_INSTALL_PREFIX={prefix.as_posix()}",
        f"-DPython3_ROOT_DIR={ctx.python_root}",
        f"-DUCR_PXR_ROOT={usd.as_posix()}",
        "-DUCR_BUILD_CLI=OFF",
        "-DBUILD_TESTING=OFF",
        "-DUCR_METAL_KERNELS=SOURCE",
        "-DUCR_BUILD_PIPELINE_ARCHIVE=OFF",
        "-DCMAKE_OSX_ARCHITECTURES=arm64",
    ]
    print("Configuring usdcc-render:", " ".join(str(part) for part in command), flush=True)
    run(command)
    run(["cmake", "--build", build_dir, "--parallel", str(ctx.jobs or os.cpu_count() or 4)])
    run(["cmake", "--install", build_dir, "--prefix", prefix])

    # Open Image Denoise 2.5.1 in plugin/usd/hdUcr/lib (found automatically by denoiser.cpp),
    # without its bundled libtbb so it shares OpenUSD's libtbb.12.dylib.
    oidn_lib = ctx.places["oidn"] / "lib"
    target = prefix / "plugin" / "usd" / "hdUcr" / "lib"
    target.mkdir(parents=True, exist_ok=True)
    taken = []
    for file in sorted(oidn_lib.iterdir()):
        stem = file.name.split(".")[0].removeprefix("lib")
        if stem in OIDN_PARTS and ".dylib" in file.name:
            if file.is_symlink():
                os.symlink(os.readlink(file), target / file.name)
            else:
                copy_file(file, target)
            taken.append(file.name)
    if not any(name.split(".")[0].removeprefix("lib") == "OpenImageDenoise_device_cpu" for name in taken):
        fail(f"No Open Image Denoise CPU device in {oidn_lib}")
    if not any(name.split(".")[0].removeprefix("lib") == "OpenImageDenoise_device_metal" for name in taken):
        fail(f"No Open Image Denoise Metal device in {oidn_lib}")
    print(f"Open Image Denoise: {', '.join(taken)}", flush=True)

    # Point each OIDN dylib's rpath at its own folder (replacing @loader_path/../lib),
    # and the CPU device additionally at the install/deploy's lib/ for libtbb.12.dylib.
    from _macho import edit, is_macho
    for file in sorted(target.iterdir()):
        if not is_macho(file):
            continue
        stem = file.name.split(".")[0].removeprefix("lib")
        new_rpaths = ["@loader_path", "@loader_path/../../../../lib"] if stem == "OpenImageDenoise_device_cpu" else ["@loader_path"]
        edit(file, new_rpaths=new_rpaths)

    return {}
