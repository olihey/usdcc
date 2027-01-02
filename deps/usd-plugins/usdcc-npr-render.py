"""The build of the usdcc-npr-render pack: usdcc NPR's Hydra render delegate (hdUsdccNpr), with
its full-frame styles for NVIDIA GPUs on Windows x64 and Linux x64.

tools/build_usd_plugin.py calls build() when deps/usd-plugins/usdcc-npr-render.json says
"hook": "usdcc-npr-render.py". It is one plain CMake project, built as the pins without a hook
are. The hook is there for CUDA: the pin's downloads are its compiler NVRTC, headers and import
libraries in four archives ("cuda_nvcc", "cuda_cudart", "cuda_nvrtc", "cuda_cccl"), which CMake's
FindCUDAToolkit wants as one folder.

NVRTC compiles the styles' kernels at build time into hdUsdccNpr/resources/usdcc_npr_style.ptx, so
a runner needs no GPU. Nothing of CUDA ships: the plugin loads the NVIDIA driver's own library at
run time, and makes the styles on the CPU where there is none. Windows on Arm and Linux arm64 have
no such downloads and always use the CPU. macOS has Metal, whose kernels are in the plugin.
"""

from __future__ import annotations

import shutil

from _common import fail, remove_tree
from build_usd_plugin import _cmake_build

PACK = "usdcc-npr-render"
CUDA_PARTS = ("cuda_nvcc", "cuda_cudart", "cuda_nvrtc", "cuda_cccl")


def _cuda(ctx):
    """One CUDA toolkit folder of the pin's CUDA archives, as FindCUDAToolkit wants it."""
    cuda = ctx.work / "cuda"
    if cuda.exists():
        remove_tree(cuda)
    for name in CUDA_PARTS:
        if name not in ctx.places:
            fail(f"deps/usd-plugins/{PACK}.json downloads no {name} for this platform")
        shutil.copytree(ctx.places[name], cuda, dirs_exist_ok=True, symlinks=True)
    return cuda


def build(ctx):
    arguments = ["-DUSDCC_NPR_PXR_ROOT={usd}", "-DBUILD_TESTING=OFF"]
    with_cuda = any(name in ctx.places for name in CUDA_PARTS)
    # Said either way, so that a toolkit that happens to be on the machine makes no other pack.
    arguments.append(f"-DUSDCC_NPR_ENABLE_CUDA={'ON' if with_cuda else 'OFF'}")
    if with_cuda:
        arguments.append(f"-DCUDAToolkit_ROOT={_cuda(ctx).as_posix()}")
    _cmake_build({"cmake": arguments}, PACK, ctx.source, ctx.work / "build", ctx.prefix,
                 {name: folder.as_posix() for name, folder in ctx.places.items()}, ctx.jobs)

    # The pin may be of a version before the CUDA kernels, which takes no notice of the arguments.
    kernels = ctx.prefix / "plugin/usd/hdUsdccNpr/resources/usdcc_npr_style.ptx"
    if with_cuda and (ctx.source / "src/core/styleKernels.cu").is_file() and not kernels.is_file():
        fail(f"The install has no CUDA kernels ({kernels})")
