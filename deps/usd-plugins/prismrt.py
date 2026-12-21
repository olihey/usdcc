"""The build of the prismrt pack: PrismRT's Hydra render delegate, hdPrism, with its CPU
and its Vulkan device and its denoisers, on Windows x64 and Linux x64 (docs/PRISMRT.md).

tools/build_usd_plugin.py calls build() instead of its own configure, build and
install when deps/usd-plugins/prismrt.json says "hook": "prismrt.py". By then the
PrismRT checkout is at the pinned commit with its two submodules and both patches, and
the pin's downloads (zstd, Boost, DXC, Open Image Denoise, ISPC; vk_oidn on Windows) are
unpacked. On Linux every build is made with GCC 14 where it is installed, as Cycles' is, and
with the work folder mapped out of the binaries.

1. zstd, static, into <work>/zstd: PrismRT wants it as a CMake package, and the
   OpenUSD install has none.
2. NVIDIA's MDL SDK from source, into <work>/mdl/install, as upstream builds it
   (tools/ci/build_mdl_sdk.ps1 in PrismRT): with MDL_ENABLE_GPU_BAKER=OFF, since
   NVIDIA's own binary imports nvcuda.dll and so loads only where an NVIDIA driver
   is. It needs clang 12.0.1, which compiles the SDK's LLVM 12 bitcode, and Boost's
   headers. On Windows clang is taken out of LLVM's installer with 7-Zip; on Linux out of
   LLVM's archive, with the libtinfo.so.5 it needs from Ubuntu 22.04's package, as Ubuntu
   24.04 has none. Its image plugin links the OpenUSD install's OpenImageIO. About 3 GB of
   work folder; a build that is there already, of the same MDL_SDK, is kept.
3. The Vulkan headers, and on Windows an import library for the Vulkan loader, made from
   the loader's list of its functions: on Linux PrismRT opens the loader itself. DXC from
   Microsoft's release (the pin's download).
4. Open Image Denoise from its source, its CPU device only, with ISPC and against the
   OpenUSD install's oneTBB, as prismrt_OpenImageDenoise (OIDN_NAME), into <work>/oidn.
5. Windows: vk_oidn's package with Open Image Denoise's four prefilter networks packed for
   it by vk_oidn's pack_weights.py, into <work>/vk_oidn. vk_oidn is a library for Windows
   only, and on Linux the Vulkan device denoises with Open Image Denoise on the CPU.
6. PrismRT's CMake build, the hdPrism target only, with the Vulkan device and the
   denoisers: no PrismRT program, no Python package, no tests, no KTX.
7. Into the pack, on Windows:
     plugin/usd/hdPrism/resources/plugInfo.json   upstream's, with priority 100
     plugin/usd/hdPrism/plugin/hdPrism.dll
     bin/prism.dll, bin/prism_usd.dll             OpenUSD doesn't look beside hdPrism.dll
     bin/libmdl_sdk.dll, bin/nv_openimageio.dll   all of the MDL SDK that PrismRT loads
     bin/dxc.exe, bin/dxcompiler.dll              compile the Vulkan device's kernels
     bin/prismrt_OpenImageDenoise.dll, _core.dll, _device_cpu.dll
     plugin/usd/hdPrism/resources/vk_oidn/        vk_oidn's networks
   On Linux, where an installed pack's lib is a link to usdcc's own libraries (docs/
   USD_PLUGINS.md section 10), everything is in the delegate's folder, found through
   RUNPATHs relative to $ORIGIN:
     plugin/usd/hdPrism/resources/plugInfo.json
     plugin/usd/hdPrism/plugin/hdPrism.so
     plugin/usd/hdPrism/lib/                      libprism.so, libprism_usd.so, the MDL SDK,
                                                  libdxcompiler.so, Open Image Denoise
     plugin/usd/hdPrism/bin/dxc                   named for PrismRT by usdcc (PRISM_DXC)
   None of PrismRT's resources: its dome for an unlit stage is only for where OpenUSD's own
   (hdx's StinsonBeach.hdr) is missing, and the rest is for its program's material preview.
   A deploy has no place for a folder in a pack's bin either (tools/deploy.py).

PrismRT reads MaterialX's libraries from PRISM_MATERIALX_LIBRARY_PATH and nowhere
else: without it every material is its magenta error material. The pack doesn't
set it; usdcc does, and the pin's check. vk_oidn's networks it reads from
PRISM_VK_OIDN_WEIGHTS, else from vk_oidn/ beside prism.dll, where a deploy has no place:
usdcc sets that one too, and without it the Vulkan device denoises on the CPU.

Not macOS yet. Returns the licences of what ships besides PrismRT, as {name: folder}.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request
from pathlib import Path

from _common import LINUX, MACOS, REPO, VS_ARCH, VS_GENERATOR, WINDOWS, copy_file, fail, remove_tree
from build_usd import fetch

# The MDL SDK: NVIDIA's tag 2026.0.2, the version PrismRT's tools/deps.json names.
MDL_SDK = {"repository": "https://github.com/NVIDIA/MDL-SDK", "commit": "1b9592c1b086b691b44d1a30eee4827d1ff55b8c"}
# LLVM publishes no checksum for its installers: this is the file's when it was first fetched.
CLANG = ("12.0.1", "https://github.com/llvm/llvm-project/releases/download/llvmorg-12.0.1/LLVM-12.0.1-win64.exe",
         "fcbabc9a170208bb344f7bba8366cca57ff103d72a316781bbb77d634b9e9433")
# On Linux LLVM's archive, by the SHA-512 PrismRT's tools/deps.json gives for it.
CLANG_LINUX = ("12.0.1", "https://github.com/llvm/llvm-project/releases/download/llvmorg-12.0.1/"
               "clang+llvm-12.0.1-x86_64-linux-gnu-ubuntu-16.04.tar.xz",
               "6f1eb4ef9885ea7ce56581000e42595f72be37901c213377c8716d160b84441f"
               "d017a0a062b188e574a6873b320d3bf2c850beb9822cf4c0025c543effb37a00")
# What that clang links and Ubuntu 24.04 no longer has: libtinfo.so.5, from Ubuntu 22.04's
# package, unpacked beside clang and not installed. The file's hash when it was first fetched.
TINFO = ("http://archive.ubuntu.com/ubuntu/pool/universe/n/ncurses/libtinfo5_6.3-2_amd64.deb",
         "d2597b5aec92a930cf549e1b429ad892595813e72ec7814685ea146a9fb715e5")
# The Boost libraries whose headers the MDL SDK includes.
BOOST_LIBRARIES = ["algorithm", "core", "dynamic_bitset", "functional", "intrusive", "tokenizer", "unordered"]
# What PrismRT loads of the MDL SDK: the library and its image plugin, and the install's
# folder of them.
MDL_LIBRARIES = ["libmdl_sdk.dll", "nv_openimageio.dll"] if WINDOWS else ["libmdl_sdk.so", "nv_openimageio.so"]
MDL_FOLDER = "bin" if WINDOWS else "lib"
# What an MDL SDK build without the GPU baker and without what PrismRT doesn't use is configured with.
MDL_OPTIONS = [
    "-DMDL_ENABLE_GPU_BAKER=OFF", "-DMDL_ENABLE_CUDA_EXAMPLES=OFF", "-DMDL_BUILD_SDK_EXAMPLES=OFF",
    "-DMDL_BUILD_CORE_EXAMPLES=OFF", "-DMDL_ENABLE_D3D12_EXAMPLES=OFF", "-DMDL_ENABLE_OPENGL_EXAMPLES=OFF",
    "-DMDL_ENABLE_VULKAN_EXAMPLES=OFF", "-DMDL_ENABLE_OPTIX7_EXAMPLES=OFF", "-DMDL_ENABLE_QT_EXAMPLES=OFF",
    "-DMDL_ENABLE_AXF_EXAMPLES=OFF", "-DMDL_ENABLE_MATERIALX=OFF", "-DMDL_BUILD_ARNOLD_PLUGIN=OFF",
    "-DMDL_BUILD_DOCUMENTATION=OFF", "-DMDL_ENABLE_UNIT_TESTS=OFF", "-DMDL_ENABLE_PYTHON_BINDINGS=OFF",
    "-DMDL_BUILD_OPENIMAGEIO_PLUGIN=ON",
]
# The Vulkan headers the Vulkan device is compiled with, and the loader, of which only the list
# of its functions is used: the tag of Vulkan SDK 1.4.321.0, the version PrismRT's
# tools/deps.json names.
VULKAN_HEADERS = {"repository": "https://github.com/KhronosGroup/Vulkan-Headers",
                  "commit": "2cd90f9d20df57eac214c148f3aed885372ddcfe"}
VULKAN_LOADER = {"repository": "https://github.com/KhronosGroup/Vulkan-Loader",
                 "commit": "da8d2caad9341ca8c5a7c3deba217d7da50a7c24"}
# What the pack has of DXC, which compiles the Vulkan device's kernels when a scene is
# rendered: the program and the compiler, in Microsoft's release. Not dxil, which signs DXIL
# and SPIR-V has no use for.
DXC_FILES = ["bin/x64/dxc.exe", "bin/x64/dxcompiler.dll"] if WINDOWS else ["bin/dxc", "lib/libdxcompiler.so"]
# Open Image Denoise's libraries with its CPU device, which PrismRT loads at its first denoise,
# under a name of their own (OIDN_LIBRARY_NAME): the Cycles pack has Blender's build under
# Open Image Denoise's own names, and the first of two libraries with one name serves both
# (docs/USD_PLUGINS.md §2).
OIDN_NAME = "prismrt_OpenImageDenoise"
OIDN_PARTS = ["", "_core", "_device_cpu"]
# vk_oidn's converter of Open Image Denoise's networks to its own format, at the commit of the
# tag of the package the pin downloads. Its hash is the file's from that URL.
VK_OIDN_PACKER = ("https://raw.githubusercontent.com/nvpro-samples/vk_oidn/81b75b54f064da71f79b821eab067de81cfe65d6/"
                  "tools/pack_weights.py", "06a8b65e6ceacb0471180ea1cdbc08bcbf3709bfdcadb2a3efed5b362852f26e")
# The prefilter networks of the albedo and the normal, which vk_oidn's package doesn't have.
VK_OIDN_MODELS = ["rt_alb", "rt_alb_large", "rt_nrm", "rt_nrm_large"]
# CMake 4 refuses the minimum versions that zstd's and the MDL SDK's projects still name.
OLD_PROJECTS = "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"


def _generator():
    return ["-G", VS_GENERATOR, "-A", VS_ARCH] if WINDOWS else ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"]


def _python(ctx):
    return Path(ctx.python_root, "python.exe") if WINDOWS else Path(sys.executable)


def _fetch(downloads, url, algorithm, digest):
    """The file at `url` in `downloads`, downloaded unless it is there already, checked by
    its `algorithm` (sha256, sha512) hash."""
    downloads.mkdir(parents=True, exist_ok=True)
    file = downloads / url.rsplit("/", 1)[-1]
    if file.is_file() and hashlib.new(algorithm, file.read_bytes()).hexdigest() == digest:
        return file
    print(f"Downloading {url}", flush=True)
    partial = file.with_name(file.name + ".partial")
    try:
        with urllib.request.urlopen(url, timeout=120) as response, partial.open("wb") as output:
            shutil.copyfileobj(response, output, 1024 * 1024)
    except OSError as error:
        fail(f"Downloading {url} failed: {error}")
    found = hashlib.new(algorithm, partial.read_bytes()).hexdigest()
    if found != digest:
        fail(f"{url} isn't the file prismrt.py names: its {algorithm} is {found}, not {digest}")
    partial.replace(file)
    return file


def _copy_library(file, folder):
    """Copies a library into `folder`, a link (libfoo.so -> libfoo.so.1) as a link."""
    folder.mkdir(parents=True, exist_ok=True)
    target = folder / file.name
    if target.is_symlink() or target.exists():
        target.unlink()
    if file.is_symlink():
        os.symlink(os.readlink(file), target)
    else:
        copy_file(file, target)


def _linux_environment(work):
    """Linux: GCC 14 where it is installed, and the work folder out of every binary built."""
    if shutil.which("g++-14") and shutil.which("gcc-14"):
        os.environ["CC"], os.environ["CXX"] = "gcc-14", "g++-14"
    mapped = f"-ffile-prefix-map={work}=."
    for name in ("CFLAGS", "CXXFLAGS"):
        if mapped not in os.environ.get(name, ""):
            os.environ[name] = f"{mapped} {os.environ.get(name, '')}".strip()


def _zstd(ctx):
    """zstd as a static library with its CMake package, in <work>/zstd."""
    install = ctx.work / "zstd"
    if (install / "lib" / "cmake" / "zstd").is_dir():
        return install
    build = ctx.work / "zstd-build"
    ctx.run(["cmake", "-S", ctx.places["zstd"] / "build" / "cmake", "-B", build, *_generator(), OLD_PROJECTS,
             f"-DCMAKE_INSTALL_PREFIX={install.as_posix()}", "-DZSTD_BUILD_SHARED=OFF", "-DZSTD_BUILD_STATIC=ON",
             "-DZSTD_BUILD_PROGRAMS=OFF", "-DZSTD_BUILD_TESTS=OFF",
             # Linked into a shared library.
             "-DCMAKE_POSITION_INDEPENDENT_CODE=ON"])
    ctx.run(["cmake", "--build", build, "--config", "Release", "--target", "install"])
    return install


def _vulkan(ctx):
    """What the Vulkan device is built with: the folder of the Vulkan headers, an import
    library for vulkan-1.dll, and a folder with the headers' licence.

    No Vulkan SDK, whose installer has no part that can be taken alone. The import library
    is made from the loader's own list of its functions: prism.dll loads vulkan-1.dll at
    its first Vulkan device, from the GPU driver's install, and the pack brings no loader.
    On Linux PrismRT opens libvulkan.so.1 itself and links the headers only; CMake's
    FindVulkan wants a library all the same, and gets an empty file, which a link would
    refuse."""
    folder = ctx.work / "vulkan"
    headers, loader, library = folder / "headers", folder / "loader", folder / "lib" / "vulkan-1.lib"
    fetch(VULKAN_HEADERS, REPO / "deps" / "usd-plugins", headers)
    if not WINDOWS:
        library = folder / "lib" / "libvulkan-not-linked.so"
        library.parent.mkdir(parents=True, exist_ok=True)
        library.write_bytes(b"")
        return headers / "include", library, _vulkan_licence(ctx, headers)
    fetch(VULKAN_LOADER, REPO / "deps" / "usd-plugins", loader)
    definitions = loader / "loader" / "vulkan-1.def"
    if not definitions.is_file():
        fail(f"The Vulkan loader at {VULKAN_LOADER['commit'][:10]} has no loader/vulkan-1.def")
    marker = folder / "lib" / "built.txt"
    if not (library.is_file() and marker.is_file() and marker.read_text(encoding="utf-8") == VULKAN_LOADER["commit"]):
        # A CMake project, for the librarian of the toolset that builds everything else.
        project = folder / "import"
        project.mkdir(parents=True, exist_ok=True)
        library.parent.mkdir(parents=True, exist_ok=True)
        (project / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            "project(vulkan_import C)\n"
            "add_custom_target(vulkan_import ALL COMMAND \"${CMAKE_AR}\" /nologo /machine:x64\n"
            f"    \"/def:{definitions.as_posix()}\" \"/out:{library.as_posix()}\" VERBATIM)\n",
            encoding="utf-8", newline="\n")
        ctx.run(["cmake", "-S", project, "-B", project / "build", *_generator()])
        ctx.run(["cmake", "--build", project / "build", "--config", "Release"])
        if not library.is_file():
            fail(f"No import library for vulkan-1.dll was made from {definitions}")
        marker.write_text(VULKAN_LOADER["commit"], encoding="utf-8", newline="\n")
    return headers / "include", library, _vulkan_licence(ctx, headers)


def _vulkan_licence(ctx, headers):
    """The headers are under Apache-2.0 or MIT, as one chooses: LICENSE.md says so, and the
    two texts are in LICENSES."""
    licence = ctx.work / "licences" / "vulkan-headers"
    licence.mkdir(parents=True, exist_ok=True)
    copy_file(headers / "LICENSE.md", licence)
    for name in ("Apache-2.0.txt", "MIT.txt"):
        shutil.copyfile(headers / "LICENSES" / name, licence / f"LICENSE-{name}")
    return licence


def _dxc(ctx):
    """Microsoft's release of DXC: the files of it the pack has, the program first, and a
    folder with their licences."""
    root = ctx.places["dxc"]
    files = [root / name for name in DXC_FILES]
    for file in files:
        if not file.is_file():
            fail(f"The DXC release has no {file.relative_to(root).as_posix()}")
    # LICENSE-MS.txt is dxil's, which stays behind. The Windows release has an MIT text too.
    licence = ctx.work / "licences" / "dxc"
    if licence.exists():
        remove_tree(licence)
    licence.mkdir(parents=True)
    copy_file(root / "LICENSE-LLVM.txt", licence)
    if (root / "LICENSE-MIT.txt").is_file():
        copy_file(root / "LICENSE-MIT.txt", licence)
    return files, licence


def _oidn_files(install):
    """The files of Open Image Denoise's install the pack has: on Linux each library's links
    too. Empty unless every part is there."""
    files = []
    for part in OIDN_PARTS:
        if WINDOWS:
            found = [install / "bin" / f"{OIDN_NAME}{part}.dll"]
        else:
            found = sorted((install / "lib").glob(f"lib{OIDN_NAME}{part}.so*"))
        if not any(file.is_file() and not file.is_symlink() for file in found):
            return []
        files += found
    return files


def _oidn(ctx):
    """Open Image Denoise with its CPU device only, from Intel's source release and against
    the OpenUSD install's oneTBB, in <work>/oidn; the files of it the pack has.

    Not Intel's binary package: it brings a oneTBB of its own, newer than the one the
    process has loaded already, which would be used in its place."""
    install = ctx.work / "oidn"
    marker = install / "built.txt"
    wanted = f"{ctx.places['oidn'].name} {OIDN_NAME}\n"
    if marker.is_file() and marker.read_text(encoding="utf-8") == wanted and _oidn_files(install):
        return _oidn_files(install)
    ispc = ctx.places["ispc"] / "bin" / ("ispc.exe" if WINDOWS else "ispc")
    if not ispc.is_file():
        fail(f"The ISPC download has no bin/{ispc.name}: {ctx.places['ispc']}")
    build = ctx.work / "oidn-build"
    for folder in (build, install):
        if folder.exists():
            remove_tree(folder)
    ctx.run(["cmake", "-S", ctx.places["oidn"], "-B", build, *_generator(), f"-DCMAKE_INSTALL_PREFIX={install.as_posix()}",
             f"-DTBB_ROOT={ctx.usd.as_posix()}", f"-DISPC_EXECUTABLE={ispc.as_posix()}",
             "-DOIDN_DEVICE_CPU=ON", "-DOIDN_DEVICE_SYCL=OFF", "-DOIDN_DEVICE_CUDA=OFF", "-DOIDN_DEVICE_HIP=OFF",
             "-DOIDN_DEVICE_METAL=OFF", "-DOIDN_FILTER_RT=ON", "-DOIDN_FILTER_RTLIGHTMAP=OFF", "-DOIDN_APPS=OFF",
             "-DOIDN_INSTALL_DEPENDENCIES=OFF", f"-DOIDN_LIBRARY_NAME={OIDN_NAME}", "-DCMAKE_INSTALL_LIBDIR=lib"])
    ctx.run(["cmake", "--build", build, "--config", "Release", "--parallel", *([str(ctx.jobs)] if ctx.jobs else [])])
    ctx.run(["cmake", "--install", build, "--config", "Release"])
    if not _oidn_files(install):
        found = sorted(file.relative_to(install).as_posix() for file in install.rglob("*") if file.is_file())
        fail(f"Open Image Denoise's build didn't install its three libraries as {OIDN_NAME}: {found}")
    if any(install.glob("bin/tbb*.dll")) or any(install.glob("lib/libtbb*")):
        fail("Open Image Denoise's install has a oneTBB of its own: it has to use the OpenUSD install's")
    marker.write_text(wanted, encoding="utf-8", newline="\n")
    return _oidn_files(install)


def _vk_oidn(ctx):
    """vk_oidn's package in <work>/vk_oidn, with the prefilter networks packed into its
    prefilter folder, where PrismRT's build takes them from; that folder."""
    root = ctx.work / "vk_oidn"
    prefilter = root / "prefilter"
    if root.exists():
        remove_tree(root)
    shutil.copytree(ctx.places["vk_oidn"], root)
    url, sha256 = VK_OIDN_PACKER
    downloads = ctx.work / "downloads"
    packer = downloads / "vk_oidn-pack_weights.py"
    if not packer.is_file() or hashlib.sha256(packer.read_bytes()).hexdigest() != sha256:
        downloads.mkdir(parents=True, exist_ok=True)
        print(f"Downloading {url}", flush=True)
        with urllib.request.urlopen(url, timeout=120) as response:
            data = response.read()
        if hashlib.sha256(data).hexdigest() != sha256:
            fail(f"{url} isn't the file the hook names")
        packer.write_bytes(data)
    prefilter.mkdir(parents=True, exist_ok=True)
    weights = ctx.places["oidn"] / "weights"
    for model in VK_OIDN_MODELS:
        # -I: nothing of the work folder is imported.
        ctx.run([_python(ctx), "-I", packer, weights / f"{model}.tza", "-o", prefilter])
        if not (prefilter / f"{model}.vkoidnw").is_file():
            fail(f"pack_weights.py made no {model}.vkoidnw")
    return prefilter


def _clang(downloads, folder):
    """clang 12.0.1 out of LLVM's installer, which is unpacked into `folder` and not run;
    clang.exe."""
    version, url, sha256 = CLANG
    root = folder / f"clang-{version}"
    clang = root / "bin" / "clang.exe"
    if clang.is_file():
        return clang
    installer = _fetch(downloads, url, "sha256", sha256)
    seven_zip = shutil.which("7z") or next(
        (str(file) for file in [Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "7-Zip" / "7z.exe"]
         if file.is_file()), None) or fail("The MDL SDK's build needs 7-Zip (7z) to unpack LLVM's installer")
    if root.exists():
        remove_tree(root)
    unpack = [seven_zip, "x", str(installer), f"-o{root}", "-y", "bin/clang.exe", "lib/clang/*"]
    if subprocess.run(unpack, stdout=subprocess.DEVNULL).returncode != 0 or not clang.is_file():
        fail(f"Unpacking clang from {installer} failed")
    return clang


def _clang_linux(downloads, folder):
    """clang 12.0.1 out of LLVM's archive, unpacked into `folder` with the libtinfo.so.5 it
    links, which its RUNPATH finds; clang."""
    version, url, sha512 = CLANG_LINUX
    root = folder / f"clang-{version}"
    major = version.split(".")[0]
    clang = root / "bin" / "clang"
    if clang.is_file() and subprocess.run([clang, "--version"], capture_output=True).returncode == 0:
        return clang
    archive = _fetch(downloads, url, "sha512", sha512)
    if root.exists():
        remove_tree(root)
    root.mkdir(parents=True)
    # Of the whole toolchain only the compiler and its own headers.
    extracted = subprocess.run(["tar", "-xJf", archive, "-C", root, "--strip-components=1", "--wildcards",
                               f"*/bin/clang-{major}", "*/lib/clang/*"])
    if extracted.returncode != 0:
        fail(f"Unpacking clang from {archive} failed")
    (root / "bin" / "clang").symlink_to(f"clang-{major}")
    package = _fetch(downloads, TINFO[0], "sha256", TINFO[1])
    unpacked = folder / "libtinfo5"
    if unpacked.exists():
        remove_tree(unpacked)
    if subprocess.run(["dpkg-deb", "-x", package, unpacked]).returncode != 0:
        fail(f"Unpacking {package} failed")
    library = next(unpacked.glob("lib/*/libtinfo.so.5"), None) or fail(f"{package} has no libtinfo.so.5")
    shutil.copyfile(library.resolve(), root / "lib" / "libtinfo.so.5")
    from _elf import set_runpath
    set_runpath(root / "bin" / f"clang-{major}", ["$ORIGIN/../lib"])
    result = subprocess.run([clang, "--version"], capture_output=True, text=True)
    if result.returncode != 0:
        fail(f"{clang} doesn't run: {result.stderr.strip()}")
    return clang


def _mdl_sdk(ctx):
    """The MDL SDK without its GPU baker, built from source; its install folder and the
    folder of the Boost headers' licence."""
    folder = ctx.work / "mdl"
    source, build, install, boost = folder / "src", folder / "build", folder / "install", folder / "boost"
    marker = folder / "built.txt"
    wanted = json.dumps([MDL_SDK["commit"], CLANG[0], MDL_OPTIONS, str(ctx.places["boost"].name)]) + "\n"
    if marker.is_file() and marker.read_text(encoding="utf-8") == wanted \
            and all((install / MDL_FOLDER / name).is_file() for name in MDL_LIBRARIES):
        print(f"The MDL SDK at {MDL_SDK['commit'][:10]}: already built", flush=True)
        return install, ctx.places["boost"]
    folder.mkdir(parents=True, exist_ok=True)

    # The Git LFS files are examples and test data.
    os.environ["GIT_LFS_SKIP_SMUDGE"] = "1"
    fetch(MDL_SDK, REPO / "deps" / "usd-plugins", source)
    clang = _clang(ctx.work / "downloads", folder) if WINDOWS else _clang_linux(ctx.work / "downloads", folder)

    ctx.run(["cmake", "-S", ctx.places["boost"], "-B", folder / "boost-build", *_generator(),
             f"-DCMAKE_INSTALL_PREFIX={boost.as_posix()}", "-DBUILD_TESTING=OFF",
             f"-DBOOST_INCLUDE_LIBRARIES={';'.join(BOOST_LIBRARIES)}"])
    ctx.run(["cmake", "--build", folder / "boost-build", "--config", "Release", "--target", "install"])

    jobs = ctx.jobs or os.cpu_count() or 4
    env = dict(os.environ)
    root = str(folder)
    # No folder of this build in the bitcode clang compiles; nor, on Windows, in __FILE__ or
    # as the .pdb's place (on Linux _linux_environment() maps the work folder out).
    env["CCC_OVERRIDE_OPTIONS"] = f"+-ffile-prefix-map={folder.as_posix()}=. +-ffile-prefix-map={root}=."
    platform = []
    if WINDOWS:
        # The SDK's CMakeLists.txt stops on Windows without a toolchain file. It expects
        # vcpkg's; everything it needs is on CMAKE_PREFIX_PATH, so an empty one does.
        toolchain = folder / "empty-toolchain.cmake"
        toolchain.write_text("# Empty on purpose.\n", encoding="ascii")
        env["CL"] = f"/d1trimfile:{root}\\ " + env.get("CL", "")
        env["LINK"] = "/PDBALTPATH:%_PDB% " + env.get("LINK", "")
        # Visual Studio builds the projects side by side; this also compiles each one's files so.
        env["_CL_"] = f"/MP{jobs}"
        platform = ["-T", "host=x64", f"-DCMAKE_TOOLCHAIN_FILE={toolchain.as_posix()}",
                    # The static runtime, which is the SDK's default, for its LLVM too.
                    "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded", "-DCMAKE_VS_GLOBALS=VcpkgEnabled=false"]
    else:
        platform = ["-DCMAKE_INSTALL_LIBDIR=lib"]
    if build.exists():
        remove_tree(build)
    if install.exists():
        remove_tree(install)
    ctx.run(["cmake", "-S", source, "-B", build, *_generator(), *platform, OLD_PROJECTS,
             f"-DCMAKE_PREFIX_PATH={boost.as_posix()};{ctx.usd.as_posix()}",
             f"-Dclang_PATH={clang.as_posix()}", f"-Dpython_PATH={_python(ctx).as_posix()}",
             f"-DCMAKE_INSTALL_PREFIX={install.as_posix()}", *MDL_OPTIONS], env=env)
    ctx.run(["cmake", "--build", build, "--config", "Release", "--parallel", str(jobs)], env=env)
    ctx.run(["cmake", "--install", build, "--config", "Release"])

    for name in MDL_LIBRARIES:
        library = install / MDL_FOLDER / name
        if not library.is_file():
            found = sorted(file.relative_to(install).as_posix() for file in install.glob("*/*") if file.is_file())
            fail(f"The MDL SDK's build installed no {MDL_FOLDER}/{name}: {found}")
        # The reason for this build: the library has to load without an NVIDIA driver.
        if (b"nvcuda" if WINDOWS else b"libcuda.so") in library.read_bytes().lower():
            fail(f"{library} still names the CUDA driver's library")
    for name in ("LICENSE.md", "LICENSE_IMAGES.md", "LICENSE_THIRD_PARTY.md"):
        copy_file(source / name, install)
    marker.write_text(wanted, encoding="utf-8", newline="\n")
    return install, ctx.places["boost"]


def build(ctx):
    if MACOS:
        fail("deps/usd-plugins/prismrt.py builds on Windows and Linux only so far (docs/PRISMRT.md section 6)")
    run, work, usd, source, prefix = ctx.run, ctx.work, ctx.usd, ctx.source, ctx.prefix
    if LINUX:
        _linux_environment(work)
    zstd = _zstd(ctx)
    mdl, boost = _mdl_sdk(ctx)
    vulkan_include, vulkan_library, vulkan_licence = _vulkan(ctx)
    dxc_files, dxc_licence = _dxc(ctx)
    oidn_files = _oidn(ctx)
    oidn = work / "oidn"
    vk_oidn_weights = _vk_oidn(ctx) if WINDOWS else None

    build_dir = work / "build"
    run(["cmake", "-S", source, "-B", build_dir, *_generator(), OLD_PROJECTS,
         f"-DCMAKE_PREFIX_PATH={usd.as_posix()};{zstd.as_posix()};{oidn.as_posix()}", f"-Dpxr_DIR={usd.as_posix()}",
         f"-DMDL_SDK_DIR={mdl.as_posix()}", f"-DPython3_ROOT_DIR={ctx.python_root}",
         "-DPRISM_BUILD_HYDRA=ON", "-DPRISM_BUILD_PYTHON=OFF", "-DPRISM_INSTALL_USDVIEW_PLUGIN=OFF",
         # The OpenUSD install's libraries are not the versions PrismRT pins.
         "-DPRISM_STRICT_DEPENDENCY_VERSIONS=OFF",
         # No folder of this build in the libraries.
         "-DPRISM_EMBED_BUILD_PATHS=OFF",
         # The Vulkan device. DXC is named for the configuration to find one; the library looks
         # for its own at run time, in PRISM_DXC and on PATH.
         "-DPRISM_ENABLE_VULKAN=ON", f"-DVulkan_INCLUDE_DIR={vulkan_include.as_posix()}",
         f"-DVulkan_LIBRARY={vulkan_library.as_posix()}", f"-DPRISM_DXC={dxc_files[0].as_posix()}",
         # The denoisers: Open Image Denoise on the CPU, and on Windows vk_oidn on the Vulkan
         # device.
         "-DPRISM_ENABLE_OIDN=ON",
         *(["-DPRISM_ENABLE_VK_OIDN=ON", f"-Dvk_oidn_DIR={(vk_oidn_weights.parent / 'lib' / 'cmake' / 'vk_oidn').as_posix()}"]
           if WINDOWS else ["-DPRISM_ENABLE_VK_OIDN=OFF"]),
         # Part of libktx has no open-source licence.
         "-DPRISM_ENABLE_KTX=OFF",
         # A test of the build's, which compiles the kernels with DXC.
         "-DPRISM_CHECK_SHADERS=OFF"])
    run(["cmake", "--build", build_dir, "--config", "Release", "--parallel", *([str(ctx.jobs)] if ctx.jobs else []),
         "--target", "hdPrism"])

    # Not PrismRT's own install, which wants every target built. The delegate goes where
    # OpenUSD's plugin/usd/plugInfo.json finds it (*/resources/), laid out as upstream has it.
    delegate = prefix / "plugin" / "usd" / "hdPrism"
    (delegate / "resources").mkdir(parents=True, exist_ok=True)
    info = json.loads((build_dir / "hydra" / "resources" / "plugInfo.json").read_text(encoding="utf-8"))
    # plugin/hdPrism.<dll|so>, below the plugin's Root, "..".
    library_path = info["Plugins"][0]["LibraryPath"]
    (delegate / library_path).parent.mkdir(parents=True, exist_ok=True)
    copy_file(build_dir / "hydra" / library_path, delegate / library_path)
    renderer = info["Plugins"][0]["Info"]["Types"].get("HdPrismRendererPlugin") \
        or fail("PrismRT's plugInfo.json has no HdPrismRendererPlugin")
    # Upstream's 0 is Storm's own, and the lowest is the default renderer of a fresh profile.
    renderer["priority"] = 100
    (delegate / "resources" / "plugInfo.json").write_text(json.dumps(info, indent=4) + "\n", encoding="utf-8", newline="\n")

    if WINDOWS:
        binaries = prefix / "bin"
        binaries.mkdir(parents=True, exist_ok=True)
        for name in ("prism.dll", "prism_usd.dll"):
            copy_file(build_dir / "Release" / name, binaries)
        for name in MDL_LIBRARIES:
            copy_file(mdl / MDL_FOLDER / name, binaries)
        # On PATH in usdcc, as a pack's bin is, where PrismRT looks for "dxc".
        for file in [*dxc_files, *oidn_files]:
            copy_file(file, binaries)
        # vk_oidn's prefilter networks, which PrismRT looks for beside prism.dll unless
        # PRISM_VK_OIDN_WEIGHTS names their folder: a deploy has no place for a folder in a
        # pack's bin, so they are with the delegate's resources, and usdcc names them
        # (usdcc/usd/prismrt_runtime.h).
        weights = delegate / "resources" / "vk_oidn"
        weights.mkdir(parents=True, exist_ok=True)
        for model in VK_OIDN_MODELS:
            copy_file(vk_oidn_weights / f"{model}.vkoidnw", weights)
    else:
        _linux_layout(build_dir, delegate, [mdl / MDL_FOLDER / name for name in MDL_LIBRARIES], dxc_files, oidn_files)

    # PrismRT's list of what it is made of, beside its LICENSE and NOTICE, which
    # tools/build_usd_plugin.py takes from the top of the checkout.
    notices = prefix / "licenses" / "usd-plugins" / "prismrt" / "prismrt-notices"
    notices.mkdir(parents=True, exist_ok=True)
    copy_file(source / "THIRD_PARTY_NOTICES.md", notices)
    # And the notices of code compiled into prism.dll that isn't a submodule, as PrismRT's own
    # packages carry them: two it keeps as files, and nlohmann/json's, which tinygltf brings
    # as one header with its licence at the top.
    for name in ("NVIDIA-OptiX-samples-LICENSE.txt", "embree-tinyobj-example-LICENSE.txt"):
        copy_file(source / "tools" / "licenses" / name, notices)
    json_header = (source / "external" / "tinygltf" / "json.hpp").read_text(encoding="utf-8").replace("\r\n", "\n")
    json_notice = re.search(r"Licensed under the MIT License.*?SOFTWARE\.\n", json_header, re.S) \
        or fail("No MIT notice at the top of tinygltf's json.hpp")
    (notices / "nlohmann-json-LICENSE.txt").write_text(json_notice.group(0), encoding="utf-8", newline="\n")

    # zstd is under the BSD licence or the GPL, as one chooses: only the first goes along.
    zstd_licence = work / "licences" / "zstd"
    zstd_licence.mkdir(parents=True, exist_ok=True)
    copy_file(ctx.places["zstd"] / "LICENSE", zstd_licence)
    # Open Image Denoise's licence and the list of what it is made of; vk_oidn's licence and
    # notice, and the licence of the networks, which are Open Image Denoise's.
    oidn_licence = work / "licences" / "oidn"
    vk_oidn_licence = work / "licences" / "vk_oidn"
    for folder in (oidn_licence, vk_oidn_licence):
        if folder.exists():
            remove_tree(folder)
        folder.mkdir(parents=True)
    copy_file(ctx.places["oidn"] / "LICENSE.txt", oidn_licence)
    # Renamed as licences, which is what tools/build_usd_plugin.py takes from the folder.
    for file in ctx.places["oidn"].glob("third-party-programs*.txt"):
        shutil.copyfile(file, oidn_licence / f"LICENSE-{file.name}")
    licences = {"mdl-sdk": mdl, "boost": boost, "zstd": zstd_licence, "dxc": dxc_licence,
                "vulkan-headers": vulkan_licence, "oidn": oidn_licence}
    if WINDOWS:
        for name in ("LICENSE", "NOTICE"):
            copy_file(ctx.places["vk_oidn"] / name, vk_oidn_licence)
        shutil.copyfile(ctx.places["oidn"] / "weights" / "LICENSE.txt", vk_oidn_licence / "LICENSE-oidn-weights.txt")
        licences["vk_oidn"] = vk_oidn_licence
    return licences


def _linux_layout(build_dir, delegate, mdl_files, dxc_files, oidn_files):
    """Linux: PrismRT's libraries, the MDL SDK's, DXC's compiler and Open Image Denoise in
    the delegate's lib, DXC's program in its bin, and the RUNPATHs that find them there and
    OpenUSD's libraries in the pack's lib, four folders up."""
    from _elf import elf_files, set_runpath
    libraries, programs = delegate / "lib", delegate / "bin"
    built = []
    for name in ("libprism.so", "libprism_usd.so"):
        found = sorted(file for file in build_dir.rglob(f"{name}*") if "CMakeFiles" not in file.parts)
        if not found:
            fail(f"PrismRT's build has no {name}")
        built += found
    for file in [*built, *mdl_files, *dxc_files[1:], *oidn_files]:
        _copy_library(file, libraries)
    programs.mkdir(parents=True, exist_ok=True)
    copy_file(dxc_files[0], programs)
    usd_lib = "$ORIGIN/../../../../lib"
    for file in elf_files(delegate / "plugin"):
        set_runpath(file, ["$ORIGIN/../lib", usd_lib])
    for file in elf_files(libraries):
        set_runpath(file, ["$ORIGIN", usd_lib])
    set_runpath(programs / dxc_files[0].name, ["$ORIGIN/../lib"])
