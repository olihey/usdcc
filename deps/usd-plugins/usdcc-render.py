"""The build of the usdcc-render pack: usdcc Render's Hydra render delegate (hdUcr)
and Open Image Denoise 2.5.1 (CPU + Metal devices on macOS, CPU + CUDA on Windows).

tools/build_usd_plugin.py calls build() when deps/usd-plugins/usdcc-render.json says
"hook": "usdcc-render.py". By then the usdcc-render checkout is at the pinned commit
and the pin's downloads are unpacked into ctx.places: Open Image Denoise ("oidn"), and
on Windows CUDA's NVRTC, headers and import libraries ("cuda_nvcc", "cuda_cudart",
"cuda_nvrtc", "cuda_cccl").

1. Configure, build and install hdUcr with CMake against the OpenUSD install:
   - UCR_BUILD_CLI=OFF and BUILD_TESTING=OFF: Hydra plugin only.
   - macOS: UCR_METAL_KERNELS=SOURCE and UCR_BUILD_PIPELINE_ARCHIVE=OFF: embeds the Metal
     kernel source so CI needs no separate MetalToolchain download and ships no
     GPU-specific binary pipeline archive; kernels compile natively on first use.
     Metal 4 / MetalFX 4 calls are guarded by @available(macOS 26.0, *) so hdUcr
     targets macOS 14.0+, loads cleanly on macOS 14/15 (falling back to CPU Embree),
     and runs Metal 4 on macOS 26+.
   - Windows: Visual Studio 2022, as every pack there, with the OptiX backend
     (UCR_ENABLE_OPTIX=ON). Its kernels are compiled at build time by CUDA's NVRTC into
     hdUcr/resources/ucr_kernels.ptx and ucr_interactive.ptx; nothing of CUDA or OptiX
     ships, as the plugin loads the NVIDIA driver's own at run time and renders on the
     CPU where there is none. The four CUDA archives are merged into one toolkit folder.
     The OptiX headers (NVIDIA's SDK licence; only built with) come from NVIDIA/optix-dev
     at OPTIX_HEADERS' commit, fetched by git, which checks the commit.
2. Copy Open Image Denoise's base library, core and devices into plugin/usd/hdUcr/lib/,
   where hdUcr looks for it (never lib/, which in an installed pack is a link to usdcc's
   own libraries; never OIDN's bundled TBB, so it shares OpenUSD's).
   - macOS: the CPU and Metal devices. Each OIDN library gets @loader_path-relative
     rpaths so it loads from the pack and finds libtbb.12.dylib in the deploy's lib/.
   - Windows: the CPU and CUDA devices. hdUcr loads OpenImageDenoise.dll by its path,
     which has Windows look in its folder for the core; the devices the core loads
     from its own folder; tbb12.dll is OpenUSD's, loaded already. Not the HIP and SYCL
     devices (AMD and Intel GPUs), nor SYCL's runtime.
"""

from __future__ import annotations

import os
import shutil
from pathlib import Path

from _common import MACOS, VS_ARCH, VS_GENERATOR, WINDOWS, copy_file, fail, remove_tree

OIDN_PARTS = (
    "OpenImageDenoise",
    "OpenImageDenoise_core",
    "OpenImageDenoise_device_cpu",
) + (("OpenImageDenoise_device_metal",) if MACOS else ("OpenImageDenoise_device_cuda",) if WINDOWS else ())

# NVIDIA's OptiX headers, the version usdcc-render's own CI builds with (its release.yml).
OPTIX_HEADERS = ("https://github.com/NVIDIA/optix-dev", "f1f6dd803f3159992d248178f6e09421c6eb8b6d")  # v9.1.0

CUDA_PARTS = ("cuda_nvcc", "cuda_cudart", "cuda_nvrtc", "cuda_cccl")


def _cuda(ctx):
    """One CUDA toolkit folder of the pin's CUDA archives, as FindCUDAToolkit wants it."""
    cuda = ctx.work / "cuda"
    if cuda.exists():
        remove_tree(cuda)
    for name in CUDA_PARTS:
        if name not in ctx.places:
            fail(f"deps/usd-plugins/usdcc-render.json downloads no {name} for this platform")
        shutil.copytree(ctx.places[name], cuda, dirs_exist_ok=True)
    return cuda


def _optix_headers(ctx):
    """NVIDIA/optix-dev at OPTIX_HEADERS' commit."""
    repository, commit = OPTIX_HEADERS
    folder = ctx.work / "optix-dev"
    if not (folder / ".git").is_dir():
        if folder.exists():
            remove_tree(folder)
        ctx.run(["git", "init", "-q", folder])
    ctx.run(["git", "-C", folder, "fetch", "-q", "--depth", "1", repository, commit])
    ctx.run(["git", "-C", folder, "checkout", "-q", "--force", "FETCH_HEAD"])
    if not (folder / "include" / "optix.h").is_file():
        fail(f"{repository} at {commit} has no include/optix.h")
    return folder


def build(ctx):
    if not (MACOS or WINDOWS):
        fail("The usdcc-render pack supports macos-arm64 and win64 only")

    run, work, usd, source, prefix = ctx.run, ctx.work, ctx.usd, ctx.source, ctx.prefix
    build_dir = work / "build"

    command = ["cmake", "-S", source, "-B", build_dir]
    if WINDOWS:
        command += [
            "-G", VS_GENERATOR, "-A", VS_ARCH,
            # The prebuilt OpenUSD is Release-only, so its plugins use the release CRT.
            "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL",
            "-DCMAKE_POLICY_DEFAULT_CMP0091=NEW",
            f"-DCUDAToolkit_ROOT={_cuda(ctx).as_posix()}",
            f"-DUCR_OPTIX_ROOT={_optix_headers(ctx).as_posix()}",
            "-DUCR_ENABLE_OPTIX=ON",
        ]
    else:
        command += [
            "-G", "Ninja",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DUCR_METAL_KERNELS=SOURCE",
            "-DUCR_BUILD_PIPELINE_ARCHIVE=OFF",
            "-DCMAKE_OSX_ARCHITECTURES=arm64",
        ]
    command += [
        f"-DCMAKE_PREFIX_PATH={usd.as_posix()}",
        f"-DCMAKE_INSTALL_PREFIX={prefix.as_posix()}",
        f"-DPython3_ROOT_DIR={ctx.python_root}",
        f"-DUCR_PXR_ROOT={usd.as_posix()}",
        "-DUCR_BUILD_CLI=OFF",
        "-DBUILD_TESTING=OFF",
    ]
    print("Configuring usdcc-render:", " ".join(str(part) for part in command), flush=True)
    run(command)
    run(["cmake", "--build", build_dir, "--config", "Release", "--parallel", str(ctx.jobs or os.cpu_count() or 4)])
    run(["cmake", "--install", build_dir, "--config", "Release", "--prefix", prefix])
    if WINDOWS:
        kernels = prefix / "plugin" / "usd" / "hdUcr" / "resources"
        for name in ("ucr_kernels.ptx", "ucr_interactive.ptx"):
            if not (kernels / name).is_file():
                fail(f"The install has no OptiX kernels ({kernels / name})")

    # Open Image Denoise 2.5.1 in plugin/usd/hdUcr/lib (found automatically by denoiser.cpp),
    # without its bundled TBB so it shares OpenUSD's.
    oidn_lib = ctx.places["oidn"] / ("bin" if WINDOWS else "lib")
    target = prefix / "plugin" / "usd" / "hdUcr" / "lib"
    target.mkdir(parents=True, exist_ok=True)
    taken = []
    for file in sorted(oidn_lib.iterdir()):
        stem = file.name.split(".")[0].removeprefix("lib")
        if stem in OIDN_PARTS and (file.suffix == ".dll" if WINDOWS else ".dylib" in file.name):
            if file.is_symlink():
                os.symlink(os.readlink(file), target / file.name)
            else:
                copy_file(file, target)
            taken.append(stem)
    missing = sorted(set(OIDN_PARTS) - set(taken))
    if missing:
        fail(f"No {', '.join(missing)} in {oidn_lib}")
    print(f"Open Image Denoise: {', '.join(sorted(path.name for path in target.iterdir()))}", flush=True)

    if MACOS:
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
