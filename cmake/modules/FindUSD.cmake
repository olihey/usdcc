#[[
FindUSD
-------

Locates an OpenUSD build via its own CMake package config (pxrConfig.cmake),
so usdcc can be pointed at any custom OpenUSD build rather than a version
pinned by vcpkg.

Hints:
  USD_INSTALL   - path to the OpenUSD install/build directory that contains
                  pxrConfig.cmake (CMake cache variable or environment
                  variable).

Result variables (as produced by OpenUSD's own pxrConfig.cmake):
  PXR_FOUND
  PXR_INCLUDE_DIRS
  PXR_LIBRARIES
  PXR_VERSION
]]

if(NOT USD_INSTALL AND DEFINED ENV{USD_INSTALL})
    set(USD_INSTALL "$ENV{USD_INSTALL}")
endif()

set(USD_INSTALL
    "${USD_INSTALL}"
    CACHE PATH "Path to an OpenUSD install/build directory (containing pxrConfig.cmake)")

if(USD_INSTALL)
    list(APPEND CMAKE_PREFIX_PATH "${USD_INSTALL}")
endif()

# pxrConfig.cmake names the Python OpenUSD was built with. In the prebuilt
# OpenUSD from CI (docs/CI.md) it only uses that one if it exists, which on
# another machine it doesn't, and then its find_package(Python3) only asks for
# the libraries: there would be no interpreter to embed (Python3_EXECUTABLE),
# so scripting would be off. So find this machine's own Python of the same
# version first, in the Python3_ROOT_DIR of the environment (CMake's own name for
# it), where Python's installer registers it or on PATH, and set it as pxrConfig
# would. (Never a vcpkg python3: usdcc's manifest installs none,
# cmake/ports/pybind11, but another one's tree may have it.)
if(WIN32 AND NOT DEFINED Python3_EXECUTABLE AND EXISTS "${USD_INSTALL}/pxrConfig.cmake")
    file(READ "${USD_INSTALL}/pxrConfig.cmake" _usd_config)
    set(_usd_python_built "")
    if(_usd_config MATCHES "set\\(Python3_EXECUTABLE \\[\\[([^]]*)\\]\\]\\)")
        set(_usd_python_built "${CMAKE_MATCH_1}")
    endif()
    if(NOT EXISTS "${_usd_python_built}"
       AND _usd_config MATCHES "find_dependency\\(Python3 \"([0-9]+)\\.([0-9]+)\"")
        set(_usd_python_version "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
        set(_usd_python_candidates "")
        if(DEFINED ENV{Python3_ROOT_DIR})
            file(TO_CMAKE_PATH "$ENV{Python3_ROOT_DIR}/python.exe" _python)
            list(APPEND _usd_python_candidates "${_python}")
        endif()
        foreach(_root HKEY_CURRENT_USER HKEY_LOCAL_MACHINE)
            get_filename_component(_dir "[${_root}\\SOFTWARE\\Python\\PythonCore\\${_usd_python_version}\\InstallPath]"
                                   ABSOLUTE)
            list(APPEND _usd_python_candidates "${_dir}/python.exe")
        endforeach()
        string(REPLACE "\\" "/" _usd_path "$ENV{PATH}")
        foreach(_dir IN LISTS _usd_path)
            list(APPEND _usd_python_candidates "${_dir}/python.exe")
        endforeach()
        foreach(_python IN LISTS _usd_python_candidates)
            if(NOT EXISTS "${_python}" OR _python MATCHES "/vcpkg_installed/|/WindowsApps/")
                continue()
            endif()
            execute_process(
                COMMAND "${_python}" -c "import sys; print('%d.%d' % sys.version_info[:2]); print(sys.base_prefix)"
                OUTPUT_VARIABLE _probe RESULT_VARIABLE _result ERROR_QUIET)
            string(STRIP "${_probe}" _probe)
            string(REPLACE "\n" ";" _probe "${_probe}")
            list(LENGTH _probe _probe_length)
            if(NOT _result EQUAL 0 OR NOT _probe_length EQUAL 2)
                continue()
            endif()
            list(GET _probe 0 _version)
            list(GET _probe 1 _home)
            file(TO_CMAKE_PATH "${_home}" _home)
            string(REPLACE "." "" _nodot "${_version}")
            if(_version STREQUAL _usd_python_version AND EXISTS "${_home}/libs/python${_nodot}.lib")
                set(Python3_EXECUTABLE "${_home}/python.exe" CACHE FILEPATH "OpenUSD's Python")
                set(Python3_LIBRARY "${_home}/libs/python${_nodot}.lib" CACHE FILEPATH "OpenUSD's Python")
                set(Python3_INCLUDE_DIR "${_home}/Include" CACHE PATH "OpenUSD's Python")
                message(STATUS "OpenUSD's Python ${_usd_python_version}: ${_home} (built with ${_usd_python_built})")
                break()
            endif()
        endforeach()
        if(NOT DEFINED Python3_EXECUTABLE)
            message(WARNING "OpenUSD was built with Python ${_usd_python_version} (${_usd_python_built}), which isn't "
                            "on this machine, and no other Python ${_usd_python_version} was found. Install it, or "
                            "pass -DPython3_EXECUTABLE=<its python.exe>; without it scripting is off.")
        endif()
    endif()
    unset(_usd_config)
endif()

# The same on macOS and Linux, where CI's OpenUSD names the runner's uv Python
# (/Users/runner/.local/share/uv/python/..., /opt/hostedtoolcache/...). There it
# is worse: its libusd_python links @rpath/libpython3.XY, which the programs find
# through the Python rpath CMakeLists.txt adds only once a Python is found, so
# without one usdcc doesn't even start. This machine's Python of the same version:
# uv's first (the one docs/MACOS.md and CI use; the pinned patch version of
# deps/usd.json if uv has it), then python3.XY and python3 on PATH. Only one with
# a shared libpython: the app embeds it (not a macOS framework build, docs/MACOS.md).
if(NOT WIN32 AND NOT DEFINED Python3_EXECUTABLE AND EXISTS "${USD_INSTALL}/pxrConfig.cmake")
    file(READ "${USD_INSTALL}/pxrConfig.cmake" _usd_config)
    set(_usd_python_built "")
    if(_usd_config MATCHES "set\\(Python3_EXECUTABLE \\[\\[([^]]*)\\]\\]\\)")
        set(_usd_python_built "${CMAKE_MATCH_1}")
    endif()
    if(NOT EXISTS "${_usd_python_built}"
       AND _usd_config MATCHES "find_dependency\\(Python3 \"([0-9]+)\\.([0-9]+)\"")
        set(_usd_python_version "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
        set(_usd_python_candidates "")
        set(_usd_python_requests "${_usd_python_version}")
        if(EXISTS "${CMAKE_SOURCE_DIR}/deps/usd.json")
            file(READ "${CMAKE_SOURCE_DIR}/deps/usd.json" _usd_pin)
            string(JSON _usd_pinned ERROR_VARIABLE _usd_pin_error GET "${_usd_pin}" python)
            if(NOT _usd_pin_error AND _usd_pinned MATCHES "^${_usd_python_version}\\.")
                list(PREPEND _usd_python_requests "${_usd_pinned}")
            endif()
        endif()
        find_program(_usd_uv uv)
        if(_usd_uv)
            foreach(_request IN LISTS _usd_python_requests)
                execute_process(
                    COMMAND "${_usd_uv}" python find --no-project --managed-python "${_request}"
                    OUTPUT_VARIABLE _python RESULT_VARIABLE _result ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
                if(_result EQUAL 0 AND _python)
                    list(APPEND _usd_python_candidates "${_python}")
                endif()
            endforeach()
        endif()
        unset(_usd_uv CACHE)
        foreach(_name "python${_usd_python_version}" python3)
            find_program(_usd_python_on_path NAMES "${_name}" NO_CACHE)
            if(_usd_python_on_path)
                list(APPEND _usd_python_candidates "${_usd_python_on_path}")
            endif()
        endforeach()
        foreach(_python IN LISTS _usd_python_candidates)
            if(NOT EXISTS "${_python}" OR _python MATCHES "/vcpkg_installed/")
                continue()
            endif()
            execute_process(
                COMMAND "${_python}" -c
                        "import sys, sysconfig; print('%d.%d' % sys.version_info[:2]); print(sys.executable); print(sysconfig.get_config_var('LIBDIR') or ''); print(sysconfig.get_config_var('LDLIBRARY') or ''); print(sysconfig.get_path('include'))"
                OUTPUT_VARIABLE _probe RESULT_VARIABLE _result ERROR_QUIET)
            string(STRIP "${_probe}" _probe)
            string(REPLACE "\n" ";" _probe "${_probe}")
            list(LENGTH _probe _probe_length)
            if(NOT _result EQUAL 0 OR NOT _probe_length EQUAL 5)
                continue()
            endif()
            list(GET _probe 0 _version)
            list(GET _probe 1 _executable)
            list(GET _probe 2 _libdir)
            list(GET _probe 3 _ldlibrary)
            list(GET _probe 4 _include)
            if(_version STREQUAL _usd_python_version AND _ldlibrary MATCHES "[.](so|dylib)$"
               AND EXISTS "${_libdir}/${_ldlibrary}" AND EXISTS "${_include}/Python.h")
                set(Python3_EXECUTABLE "${_executable}" CACHE FILEPATH "OpenUSD's Python")
                set(Python3_LIBRARY "${_libdir}/${_ldlibrary}" CACHE FILEPATH "OpenUSD's Python")
                set(Python3_INCLUDE_DIR "${_include}" CACHE PATH "OpenUSD's Python")
                message(STATUS "OpenUSD's Python ${_usd_python_version}: ${_executable} (built with ${_usd_python_built})")
                break()
            endif()
        endforeach()
        if(NOT DEFINED Python3_EXECUTABLE)
            message(WARNING "OpenUSD was built with Python ${_usd_python_version} (${_usd_python_built}), which isn't "
                            "on this machine, and no other Python ${_usd_python_version} with a shared libpython was "
                            "found (uv's, or on PATH). Install it (uv python install ${_usd_python_version}), or pass "
                            "-DPython3_EXECUTABLE, -DPython3_LIBRARY and -DPython3_INCLUDE_DIR. Without it scripting is "
                            "off, and on macOS usdcc won't start: OpenUSD's libusd_python needs libpython.")
        endif()
        unset(_usd_python_candidates)
        unset(_usd_python_requests)
        unset(_usd_pin)
        unset(_usd_pinned)
    endif()
    unset(_usd_config)
endif()

# find_package() keeps the folder it found pxrConfig.cmake in (pxr_DIR) and
# goes straight back there on every later configure, whatever USD_INSTALL says
# by then. So after -DUSD_INSTALL (or run.py's --usd-install) names a different
# OpenUSD, the build would still compile and link against the old one while
# run.py puts the new one's DLLs on PATH; the app then won't start ("entry point
# not found": each OpenUSD version has its own pxrInternal_v0_YY_MM namespace).
# Forget a pxr_DIR that isn't USD_INSTALL, so the search below finds that one,
# and with it the packages OpenUSD's config found inside the old install (TBB,
# OpenSubdiv, ...): their cached <Package>_DIR would pull in its headers too.
if(USD_INSTALL AND DEFINED CACHE{pxr_DIR})
    file(REAL_PATH "${USD_INSTALL}" _usd_install_real)
    if(EXISTS "${pxr_DIR}")
        file(REAL_PATH "${pxr_DIR}" _usd_old_real)
    else()
        set(_usd_old_real "${pxr_DIR}")
    endif()
    if(NOT _usd_old_real STREQUAL _usd_install_real)
        message(STATUS "OpenUSD: USD_INSTALL is now ${USD_INSTALL}; forgetting the earlier one at ${pxr_DIR}")
        get_property(_usd_cached DIRECTORY PROPERTY CACHE_VARIABLES)
        foreach(_usd_variable IN LISTS _usd_cached)
            if(_usd_variable MATCHES "_DIR$" AND NOT _usd_variable STREQUAL "pxr_DIR")
                set(_usd_value "${${_usd_variable}}")
                if(EXISTS "${_usd_value}")
                    file(REAL_PATH "${_usd_value}" _usd_value)
                endif()
                string(FIND "${_usd_value}" "${_usd_old_real}/" _usd_at)
                if(_usd_at EQUAL 0)
                    unset(${_usd_variable} CACHE)
                endif()
            endif()
        endforeach()
        unset(pxr_DIR CACHE)
        unset(_usd_cached)
        unset(_usd_variable)
        unset(_usd_value)
        unset(_usd_at)
    endif()
    unset(_usd_install_real)
    unset(_usd_old_real)
endif()

find_package(pxr CONFIG QUIET)

# OpenUSD's pxrConfig.cmake gives TBB::tbb TBB_USE_DEBUG=1 for Debug and
# RelWithDebInfo. But OpenUSD and its TBB are release builds, and on MSVC every
# usdcc configuration uses the release CRT too (top-level CMakeLists.txt,
# docs/PLAN.md §6 item 28): there it would only turn on TBB's debug assertions
# against a release TBB and make every TBB include warn "Recommend using /MDd".
# So it's dropped there (other compilers keep it for Debug), and TBB 2020's
# "tbb/task.h is deprecated" message is silenced too.
if(TARGET TBB::tbb)
    get_target_property(_usd_tbb_defs TBB::tbb INTERFACE_COMPILE_DEFINITIONS)
    if(NOT _usd_tbb_defs)
        set(_usd_tbb_defs "")
    endif()
    list(FILTER _usd_tbb_defs EXCLUDE REGEX "TBB_USE_DEBUG")
    list(APPEND _usd_tbb_defs
        "$<$<AND:$<CONFIG:Debug>,$<NOT:$<CXX_COMPILER_ID:MSVC>>>:TBB_USE_DEBUG=1>"
        TBB_SUPPRESS_DEPRECATED_MESSAGES=1)
    set_target_properties(TBB::tbb PROPERTIES INTERFACE_COMPILE_DEFINITIONS "${_usd_tbb_defs}")
    unset(_usd_tbb_defs)
endif()

# hd/dataSource.h uses the std::atomic_*() shared_ptr overloads that C++20
# deprecates (MSVC warning STL4029) in every file that includes it.
if(MSVC AND TARGET hd)
    set_property(TARGET hd APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS
        _SILENCE_CXX20_OLD_SHARED_PTR_ATOMIC_SUPPORT_DEPRECATION_WARNING)
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(
    USD
    REQUIRED_VARS PXR_INCLUDE_DIRS PXR_LIBRARIES
    VERSION_VAR PXR_VERSION
    REASON_FAILURE_MESSAGE
        "OpenUSD was not found. Pass -DUSD_INSTALL=<path> pointing at an OpenUSD install/build directory that contains pxrConfig.cmake."
)

mark_as_advanced(USD_INSTALL)
