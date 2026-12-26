# Sanitizers for usdcc's own code (docs/in-progress/STABILITY.md §2.1).
#
#   -DUSDCC_SANITIZE=address;undefined      (tools/build.py --sanitize)
#
# Builds everything this tree compiles (the libraries, the app, the plugins, the tests and
# external/qwindowkit) with the sanitizers named. What it links stays as it was built:
# OpenUSD, Qt, Python and the vcpkg packages are not instrumented, so a bug inside them is
# only seen where usdcc's code touches the memory.
#
# Included before the first add_subdirectory(), as the flags are for every target after it.
#
# A sanitizer build is for running the tests, not for shipping: about twice as slow, and
# the binaries need the compiler's runtime library. Give it a build folder of its own.
set(USDCC_SANITIZE "" CACHE STRING
    "Sanitizers to build usdcc with: empty for none, or a list such as address;undefined (docs/in-progress/STABILITY.md)")

if(USDCC_SANITIZE)
    if(MSVC)
        # /fsanitize=address exists, but not UBSan, and it hasn't been tried with the
        # release CRT every configuration here uses (see the top of CMakeLists.txt).
        message(FATAL_ERROR "USDCC_SANITIZE isn't set up for MSVC yet: use GCC or Clang (Linux, macOS)")
    endif()
    set(_usdcc_known_sanitizers address undefined thread leak)
    foreach(_usdcc_sanitizer IN LISTS USDCC_SANITIZE)
        if(NOT _usdcc_sanitizer IN_LIST _usdcc_known_sanitizers)
            message(FATAL_ERROR "USDCC_SANITIZE: no sanitizer '${_usdcc_sanitizer}' (${_usdcc_known_sanitizers})")
        endif()
    endforeach()
    if("thread" IN_LIST USDCC_SANITIZE AND ("address" IN_LIST USDCC_SANITIZE OR "leak" IN_LIST USDCC_SANITIZE))
        message(FATAL_ERROR "USDCC_SANITIZE: thread can't be combined with address or leak")
    endif()

    list(JOIN USDCC_SANITIZE "," _usdcc_sanitize_list)
    # Frame pointers and no tail calls, for stacks that name every caller.
    set(_usdcc_sanitize_compile "-fsanitize=${_usdcc_sanitize_list}" -fno-omit-frame-pointer -fno-optimize-sibling-calls)
    set(_usdcc_sanitize_link "-fsanitize=${_usdcc_sanitize_list}")
    if("undefined" IN_LIST USDCC_SANITIZE)
        # Not vptr: it compares type information across libraries, and usdcc_core hides its
        # symbols (and OpenUSD's and Qt's classes aren't instrumented), so it reports objects
        # that are what they say they are.
        list(APPEND _usdcc_sanitize_compile -fno-sanitize=vptr)
        list(APPEND _usdcc_sanitize_link -fno-sanitize=vptr)
        # A finding ends the program: a test that only printed one would still pass.
        list(APPEND _usdcc_sanitize_compile -fno-sanitize-recover=undefined)
    endif()
    add_compile_options(${_usdcc_sanitize_compile})
    add_link_options(${_usdcc_sanitize_link})
    # For code that has to know (src/cpp/app/src/sanitizer_options.cpp sets the sanitizers' options).
    add_compile_definitions(USDCC_SANITIZE=1)
    message(STATUS "usdcc: building with sanitizers: ${_usdcc_sanitize_list}")
endif()

# The sanitizers' options (src/cpp/app/src/sanitizer_options.cpp), built into a program the tests
# run: every test program, usdcc and usdcc_node. Nothing in a build without sanitizers.
set(_usdcc_sanitizer_options_source "${CMAKE_CURRENT_LIST_DIR}/../../src/cpp/app/src/sanitizer_options.cpp")
function(usdcc_sanitizer_options target)
    if(USDCC_SANITIZE)
        target_sources(${target} PRIVATE "${_usdcc_sanitizer_options_source}")
    endif()
endfunction()
