"""The build of the prismrt pack: PrismRT's Hydra render delegate, hdPrism, CPU only
(docs/PRISMRT.md).

tools/build_usd_plugin.py calls build() instead of its own configure, build and
install when deps/usd-plugins/prismrt.json says "hook": "prismrt.py". By then the
PrismRT checkout is at the pinned commit with its two submodules and
patches/prismrt-shared-include-folder.patch, and the pin's downloads (zstd, Boost)
are unpacked.

1. zstd, static, into <work>/zstd: PrismRT wants it as a CMake package, and the
   OpenUSD install has none.
2. NVIDIA's MDL SDK from source, into <work>/mdl/install, as upstream builds it
   (tools/ci/build_mdl_sdk.ps1 in PrismRT): with MDL_ENABLE_GPU_BAKER=OFF, since
   NVIDIA's own binary imports nvcuda.dll and so loads only where an NVIDIA driver
   is. It needs clang 12.0.1, which compiles the SDK's LLVM 12 bitcode (taken out of
   LLVM's installer with 7-Zip), and Boost's headers. Its image plugin links the
   OpenUSD install's OpenImageIO. About 3 GB of work folder; a build that is
   there already, of the same MDL_SDK, is kept.
3. PrismRT's CMake build, the hdPrism target only: no PrismRT program, no Python
   package, no tests, no Vulkan device, no denoiser, no KTX.
4. Into the pack:
     plugin/usd/hdPrism/resources/plugInfo.json   upstream's, with priority 100
     plugin/usd/hdPrism/plugin/hdPrism.dll
     bin/prism.dll, bin/prism_usd.dll             OpenUSD doesn't look beside hdPrism.dll
     bin/libmdl_sdk.dll, bin/nv_openimageio.dll   all of the MDL SDK that PrismRT loads
     bin/resources/default_dome/                  beside prism.dll, where PrismRT looks

PrismRT reads MaterialX's libraries from PRISM_MATERIALX_LIBRARY_PATH and nowhere
else: without it every material is its magenta error material. The pack doesn't
set it; usdcc does, and the pin's check.

Windows x64 only so far. Returns the licences of what ships besides PrismRT, as
{name: folder}.
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import urllib.request
from pathlib import Path

from _common import REPO, VS_ARCH, VS_GENERATOR, WINDOWS, copy_file, fail, remove_tree
from build_usd import fetch

# The MDL SDK: NVIDIA's tag 2026.0.2, the version PrismRT's tools/deps.json names.
MDL_SDK = {"repository": "https://github.com/NVIDIA/MDL-SDK", "commit": "1b9592c1b086b691b44d1a30eee4827d1ff55b8c"}
# LLVM publishes no checksum for its installers: this is the file's when it was first fetched.
CLANG = ("12.0.1", "https://github.com/llvm/llvm-project/releases/download/llvmorg-12.0.1/LLVM-12.0.1-win64.exe",
         "fcbabc9a170208bb344f7bba8366cca57ff103d72a316781bbb77d634b9e9433")
# The Boost libraries whose headers the MDL SDK includes.
BOOST_LIBRARIES = ["algorithm", "core", "dynamic_bitset", "functional", "intrusive", "tokenizer", "unordered"]
# What PrismRT loads of the MDL SDK: the library and its image plugin.
MDL_LIBRARIES = ["libmdl_sdk.dll", "nv_openimageio.dll"]
# What an MDL SDK build without the GPU baker and without what PrismRT doesn't use is configured with.
MDL_OPTIONS = [
    "-DMDL_ENABLE_GPU_BAKER=OFF", "-DMDL_ENABLE_CUDA_EXAMPLES=OFF", "-DMDL_BUILD_SDK_EXAMPLES=OFF",
    "-DMDL_BUILD_CORE_EXAMPLES=OFF", "-DMDL_ENABLE_D3D12_EXAMPLES=OFF", "-DMDL_ENABLE_OPENGL_EXAMPLES=OFF",
    "-DMDL_ENABLE_VULKAN_EXAMPLES=OFF", "-DMDL_ENABLE_OPTIX7_EXAMPLES=OFF", "-DMDL_ENABLE_QT_EXAMPLES=OFF",
    "-DMDL_ENABLE_AXF_EXAMPLES=OFF", "-DMDL_ENABLE_MATERIALX=OFF", "-DMDL_BUILD_ARNOLD_PLUGIN=OFF",
    "-DMDL_BUILD_DOCUMENTATION=OFF", "-DMDL_ENABLE_UNIT_TESTS=OFF", "-DMDL_ENABLE_PYTHON_BINDINGS=OFF",
    "-DMDL_BUILD_OPENIMAGEIO_PLUGIN=ON",
]
# CMake 4 refuses the minimum versions that zstd's and the MDL SDK's projects still name.
OLD_PROJECTS = "-DCMAKE_POLICY_VERSION_MINIMUM=3.5"


def _generator():
    return ["-G", VS_GENERATOR, "-A", VS_ARCH]


def _zstd(ctx):
    """zstd as a static library with its CMake package, in <work>/zstd."""
    install = ctx.work / "zstd"
    if (install / "lib" / "cmake" / "zstd").is_dir():
        return install
    build = ctx.work / "zstd-build"
    ctx.run(["cmake", "-S", ctx.places["zstd"] / "build" / "cmake", "-B", build, *_generator(), OLD_PROJECTS,
             f"-DCMAKE_INSTALL_PREFIX={install.as_posix()}", "-DZSTD_BUILD_SHARED=OFF", "-DZSTD_BUILD_STATIC=ON",
             "-DZSTD_BUILD_PROGRAMS=OFF", "-DZSTD_BUILD_TESTS=OFF"])
    ctx.run(["cmake", "--build", build, "--config", "Release", "--target", "install"])
    return install


def _clang(downloads, folder):
    """clang 12.0.1 out of LLVM's installer, which is unpacked into `folder` and not run;
    clang.exe."""
    version, url, sha256 = CLANG
    root = folder / f"clang-{version}"
    clang = root / "bin" / "clang.exe"
    if clang.is_file():
        return clang
    downloads.mkdir(parents=True, exist_ok=True)
    installer = downloads / url.rsplit("/", 1)[-1]
    if not (installer.is_file() and hashlib.sha256(installer.read_bytes()).hexdigest() == sha256):
        print(f"Downloading {url}", flush=True)
        try:
            with urllib.request.urlopen(url, timeout=120) as response, installer.open("wb") as output:
                shutil.copyfileobj(response, output, 1024 * 1024)
        except OSError as error:
            fail(f"Downloading {url} failed: {error}")
        found = hashlib.sha256(installer.read_bytes()).hexdigest()
        if found != sha256:
            fail(f"{url} isn't the file prismrt.py names: its SHA-256 is {found}, not {sha256}")
    seven_zip = shutil.which("7z") or next(
        (str(file) for file in [Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "7-Zip" / "7z.exe"]
         if file.is_file()), None) or fail("The MDL SDK's build needs 7-Zip (7z) to unpack LLVM's installer")
    if root.exists():
        remove_tree(root)
    unpack = [seven_zip, "x", str(installer), f"-o{root}", "-y", "bin/clang.exe", "lib/clang/*"]
    if subprocess.run(unpack, stdout=subprocess.DEVNULL).returncode != 0 or not clang.is_file():
        fail(f"Unpacking clang from {installer} failed")
    return clang


def _mdl_sdk(ctx):
    """The MDL SDK without its GPU baker, built from source; its install folder and the
    folder of the Boost headers' licence."""
    folder = ctx.work / "mdl"
    source, build, install, boost = folder / "src", folder / "build", folder / "install", folder / "boost"
    marker = folder / "built.txt"
    wanted = json.dumps([MDL_SDK["commit"], CLANG[0], MDL_OPTIONS, str(ctx.places["boost"].name)]) + "\n"
    if marker.is_file() and marker.read_text(encoding="utf-8") == wanted \
            and all((install / "bin" / name).is_file() for name in MDL_LIBRARIES):
        print(f"The MDL SDK at {MDL_SDK['commit'][:10]}: already built", flush=True)
        return install, ctx.places["boost"]
    folder.mkdir(parents=True, exist_ok=True)

    # The Git LFS files are examples and test data.
    os.environ["GIT_LFS_SKIP_SMUDGE"] = "1"
    fetch(MDL_SDK, REPO / "deps" / "usd-plugins", source)
    clang = _clang(ctx.work / "downloads", folder)

    ctx.run(["cmake", "-S", ctx.places["boost"], "-B", folder / "boost-build", *_generator(),
             f"-DCMAKE_INSTALL_PREFIX={boost.as_posix()}", "-DBUILD_TESTING=OFF",
             f"-DBOOST_INCLUDE_LIBRARIES={';'.join(BOOST_LIBRARIES)}"])
    ctx.run(["cmake", "--build", folder / "boost-build", "--config", "Release", "--target", "install"])

    # The SDK's CMakeLists.txt stops on Windows without a toolchain file. It expects vcpkg's;
    # everything it needs is on CMAKE_PREFIX_PATH, so an empty one does.
    toolchain = folder / "empty-toolchain.cmake"
    toolchain.write_text("# Empty on purpose.\n", encoding="ascii")
    jobs = ctx.jobs or os.cpu_count() or 4
    env = dict(os.environ)
    # No folder of this build in the libraries: not in __FILE__, not as the .pdb's place, and
    # not in the bitcode clang compiles.
    root = str(folder)
    env["CL"] = f"/d1trimfile:{root}\\ " + env.get("CL", "")
    env["LINK"] = "/PDBALTPATH:%_PDB% " + env.get("LINK", "")
    env["CCC_OVERRIDE_OPTIONS"] = f"+-ffile-prefix-map={folder.as_posix()}=. +-ffile-prefix-map={root}=."
    # Visual Studio builds the projects side by side; this also compiles each one's files so.
    env["_CL_"] = f"/MP{jobs}"
    if build.exists():
        remove_tree(build)
    if install.exists():
        remove_tree(install)
    ctx.run(["cmake", "-S", source, "-B", build, *_generator(), "-T", "host=x64", OLD_PROJECTS,
             f"-DCMAKE_TOOLCHAIN_FILE={toolchain.as_posix()}",
             # The static runtime, which is the SDK's default, for its LLVM too.
             "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded", "-DCMAKE_VS_GLOBALS=VcpkgEnabled=false",
             f"-DCMAKE_PREFIX_PATH={boost.as_posix()};{ctx.usd.as_posix()}",
             f"-Dclang_PATH={clang.as_posix()}", f"-Dpython_PATH={Path(ctx.python_root, 'python.exe').as_posix()}",
             f"-DCMAKE_INSTALL_PREFIX={install.as_posix()}", *MDL_OPTIONS], env=env)
    ctx.run(["cmake", "--build", build, "--config", "Release", "--parallel", str(jobs)], env=env)
    ctx.run(["cmake", "--install", build, "--config", "Release"])

    for name in MDL_LIBRARIES:
        library = install / "bin" / name
        if not library.is_file():
            fail(f"The MDL SDK's build installed no {name}")
        # The reason for this build: the library has to load without an NVIDIA driver.
        if b"nvcuda" in library.read_bytes().lower():
            fail(f"{library} still names nvcuda.dll")
    for name in ("LICENSE.md", "LICENSE_IMAGES.md", "LICENSE_THIRD_PARTY.md"):
        copy_file(source / name, install)
    marker.write_text(wanted, encoding="utf-8", newline="\n")
    return install, ctx.places["boost"]


def build(ctx):
    if not WINDOWS:
        fail("deps/usd-plugins/prismrt.py builds on Windows only so far (docs/PRISMRT.md section 6)")
    run, work, usd, source, prefix = ctx.run, ctx.work, ctx.usd, ctx.source, ctx.prefix
    zstd = _zstd(ctx)
    mdl, boost = _mdl_sdk(ctx)

    build_dir = work / "build"
    run(["cmake", "-S", source, "-B", build_dir, *_generator(), OLD_PROJECTS,
         f"-DCMAKE_PREFIX_PATH={usd.as_posix()};{zstd.as_posix()}", f"-Dpxr_DIR={usd.as_posix()}",
         f"-DMDL_SDK_DIR={mdl.as_posix()}", f"-DPython3_ROOT_DIR={ctx.python_root}",
         "-DPRISM_BUILD_HYDRA=ON", "-DPRISM_BUILD_PYTHON=OFF", "-DPRISM_INSTALL_USDVIEW_PLUGIN=OFF",
         # The OpenUSD install's libraries are not the versions PrismRT pins.
         "-DPRISM_STRICT_DEPENDENCY_VERSIONS=OFF",
         # No folder of this build in the libraries.
         "-DPRISM_EMBED_BUILD_PATHS=OFF",
         "-DPRISM_ENABLE_VULKAN=OFF", "-DPRISM_ENABLE_OIDN=OFF", "-DPRISM_ENABLE_VK_OIDN=OFF",
         # Part of libktx has no open-source licence.
         "-DPRISM_ENABLE_KTX=OFF",
         # Only a GPU device has shaders to check.
         "-DPRISM_CHECK_SHADERS=OFF"])
    run(["cmake", "--build", build_dir, "--config", "Release", "--parallel", *([str(ctx.jobs)] if ctx.jobs else []),
         "--target", "hdPrism"])

    # Not PrismRT's own install, which wants every target built. The delegate goes where
    # OpenUSD's plugin/usd/plugInfo.json finds it (*/resources/), laid out as upstream has it.
    delegate = prefix / "plugin" / "usd" / "hdPrism"
    (delegate / "plugin").mkdir(parents=True, exist_ok=True)
    (delegate / "resources").mkdir(parents=True, exist_ok=True)
    copy_file(build_dir / "hydra" / "plugin" / "hdPrism.dll", delegate / "plugin")
    info = json.loads((build_dir / "hydra" / "resources" / "plugInfo.json").read_text(encoding="utf-8"))
    renderer = info["Plugins"][0]["Info"]["Types"].get("HdPrismRendererPlugin") \
        or fail("PrismRT's plugInfo.json has no HdPrismRendererPlugin")
    # Upstream's 0 is Storm's own, and the lowest is the default renderer of a fresh profile.
    renderer["priority"] = 100
    (delegate / "resources" / "plugInfo.json").write_text(json.dumps(info, indent=4) + "\n", encoding="utf-8", newline="\n")

    binaries = prefix / "bin"
    binaries.mkdir(parents=True, exist_ok=True)
    for name in ("prism.dll", "prism_usd.dll"):
        copy_file(build_dir / "Release" / name, binaries)
    for name in MDL_LIBRARIES:
        copy_file(mdl / "bin" / name, binaries)
    # Of PrismRT's resources only the dome it lights an unlit stage with: the rest is for its
    # own program's material preview.
    shutil.copytree(build_dir / "Release" / "resources" / "default_dome", binaries / "resources" / "default_dome")

    # PrismRT's list of what it is made of, beside its LICENSE and NOTICE, which
    # tools/build_usd_plugin.py takes from the top of the checkout.
    notices = prefix / "licenses" / "usd-plugins" / "prismrt" / "prismrt-notices"
    notices.mkdir(parents=True, exist_ok=True)
    copy_file(source / "THIRD_PARTY_NOTICES.md", notices)

    # zstd is under the BSD licence or the GPL, as one chooses: only the first goes along.
    zstd_licence = work / "licences" / "zstd"
    zstd_licence.mkdir(parents=True, exist_ok=True)
    copy_file(ctx.places["zstd"] / "LICENSE", zstd_licence)
    return {"mdl-sdk": mdl, "boost": boost, "zstd": zstd_licence}
