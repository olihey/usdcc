# Compiler warnings for usdcc's own code (docs/in-progress/BUILD_OPTIONS.md, "Compiler warnings").
#
#   -DUSDCC_WARNINGS_AS_ERRORS=ON      a warning fails the build (-Werror, /WX)
#
# usdcc_apply_warnings() gives the warning flags to every target that compiles usdcc's own
# code: the libraries, the app, usdcc_node, the plugins and the tests, in src/ and tests/.
# Not to external/ (QWindowKit), not to what FetchContent brings in, and not to a target
# with the USDCC_NO_WARNINGS property, for code that isn't ours (Shiboken's generated
# wrappers, ufbx). Called last, once every target exists, so a new target has them
# without asking.
#
# Other people's headers don't report: OpenUSD's, Python's and the other include folders
# usdcc adds itself are SYSTEM, as an imported target's (Qt, pybind11, vcpkg's) always are.
#
# Not yet: -Wconversion and -Wsign-conversion (Qt's int and qsizetype against size_t give
# thousands), and MSVC's C4244 and C4267, their counterparts there.

option(USDCC_WARNINGS_AS_ERRORS "Fail the build on a compiler warning in usdcc's own code" OFF)

if(MSVC)
    set(USDCC_WARNING_FLAGS
        /W4
        # Off in /W4, so turned on at level 1: a class with virtual functions and a
        # non-virtual destructor (4265), a member function that hides a base class's virtual
        # one (4263), and members initialized out of their declared order (5038).
        /w14265 /w14263 /w15038
        # The narrowing conversions, as -Wconversion stays off for GCC and Clang.
        /wd4244 /wd4267
        # Headers included with <> are someone else's: usdcc's own are included with "".
        /external:anglebrackets /external:W0)
    set(_usdcc_warnings_as_errors /WX)
else()
    set(USDCC_WARNING_FLAGS
        -Wall -Wextra -Wshadow -Wnon-virtual-dtor -Woverloaded-virtual -Wimplicit-fallthrough
        -Wold-style-cast -Wformat=2
        # -Wextra's, for an aggregate initialized without its last members: usdcc leaves out
        # members that have a default on purpose (Finding{..., message} without its fixes).
        -Wno-missing-field-initializers)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # GCC 12 and 13 report out-of-bounds copies, overflowing and overlapping writes and
        # uninitialized reads inside libstdc++'s std::string and std::swap once they are inlined
        # into usdcc's code, at -O2, where there are none: `std::string(dir) + "/name.usda"` is
        # enough (GCC bugs 105329, 105651). Which of them fires differs between x64 and ARM64.
        # Clang's -Wuninitialized and -Wsometimes-uninitialized, which have found real ones, stay
        # on, and the Sanitize workflow's AddressSanitizer catches a read or write out of bounds.
        list(APPEND USDCC_WARNING_FLAGS -Wno-array-bounds -Wno-stringop-overflow -Wno-restrict -Wno-maybe-uninitialized)
    endif()
    set(_usdcc_warnings_as_errors -Werror)
endif()
if(USDCC_WARNINGS_AS_ERRORS)
    list(APPEND USDCC_WARNING_FLAGS ${_usdcc_warnings_as_errors})
endif()

function(_usdcc_warning_targets directory out)
    set(found "")
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        get_target_property(skip ${target} USDCC_NO_WARNINGS)
        if(type MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY|EXECUTABLE)$" AND NOT skip)
            list(APPEND found ${target})
        endif()
    endforeach()
    get_property(subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(subdirectory IN LISTS subdirectories)
        # Only src/ and tests/: external/ is other people's, and FetchContent's folders are
        # in the build tree.
        if(subdirectory MATCHES "^${CMAKE_SOURCE_DIR}/(src|tests)(/|$)")
            _usdcc_warning_targets("${subdirectory}" more)
            list(APPEND found ${more})
        endif()
    endforeach()
    set(${out} ${found} PARENT_SCOPE)
endfunction()

function(usdcc_apply_warnings)
    _usdcc_warning_targets("${CMAKE_SOURCE_DIR}" targets)
    foreach(target IN LISTS targets)
        target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${USDCC_WARNING_FLAGS}>")
        if(MSVC)
            # Not C4996 for the C library's getenv(), fopen() and sscanf(): usdcc uses them as
            # every platform has them, not MSVC's own _s versions.
            target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        else()
            # OpenUSD's tf/hashset.h and tf/hashmap.h include libstdc++'s <ext/hash_set> and
            # <ext/hash_map>, whose #warning about deprecated headers would otherwise be
            # reported in nearly every file. libc++ doesn't read it.
            target_compile_definitions(${target} PRIVATE _GLIBCXX_PERMIT_BACKWARD_HASH)
        endif()
    endforeach()
endfunction()
