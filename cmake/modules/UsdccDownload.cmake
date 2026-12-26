# usdcc_download(): a pinned file fetched while configuring, checked against its SHA-256.
# What UsdccRuff, UsdccUv, UsdccDebugpy, UsdccStubs and UsdccVelopack bundle comes through it.
#
# usdcc_download(<result> NAME <name> URL <url> FILE <file> SHA256 <hash> WITHOUT <text>)
#
# Sets <result> to TRUE when <file> is there and has the hash. A failed download is tried
# again after each pause of USDCC_DOWNLOAD_PAUSES. After the last one, <result> is FALSE with
# a warning that ends in <text>, what usdcc does without the file; with
# USDCC_REQUIRE_DOWNLOADS it is an error. A file with another hash is always an error, and
# is deleted.
#
# file(DOWNLOAD)'s own EXPECTED_HASH isn't used: with it a failed request stops the
# configure, even when STATUS is given.

include_guard(GLOBAL)

# CI's builds are what gets released, and nothing after the configure notices a missing part.
# GitHub sets CI on every runner, self-hosted ones too.
if("$ENV{CI}")
    set(_usdcc_require_downloads ON)
else()
    set(_usdcc_require_downloads OFF)
endif()
option(USDCC_REQUIRE_DOWNLOADS "Stop when a bundled tool or library can't be downloaded (the default on CI)"
       ${_usdcc_require_downloads})

function(usdcc_download result)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "NAME;URL;FILE;SHA256;WITHOUT" "")
    foreach(_name NAME URL FILE SHA256 WITHOUT)
        if(NOT arg_${_name})
            message(FATAL_ERROR "usdcc_download() needs ${_name}")
        endif()
    endforeach()

    # In seconds. Short where a failure is only a warning: offline, each download waits them out.
    if(DEFINED USDCC_DOWNLOAD_PAUSES)
        set(_pauses ${USDCC_DOWNLOAD_PAUSES})
    elseif(USDCC_REQUIRE_DOWNLOADS)
        set(_pauses 5 15 30)
    else()
        set(_pauses 1 2)
    endif()

    message(STATUS "Downloading ${arg_NAME}")
    foreach(_pause IN LISTS _pauses ITEMS last)
        # Without a timeout, a connection that stalls would hold up the configure for ever.
        file(DOWNLOAD "${arg_URL}" "${arg_FILE}" STATUS _status LOG _log TLS_VERIFY ON INACTIVITY_TIMEOUT 60)
        list(GET _status 0 _code)
        if(_code EQUAL 0)
            file(SHA256 "${arg_FILE}" _hash)
            string(TOLOWER "${arg_SHA256}" _expected)
            if(NOT _hash STREQUAL _expected)
                file(REMOVE "${arg_FILE}")
                message(FATAL_ERROR "${arg_NAME} from ${arg_URL} has the wrong SHA-256:\n"
                                    "  expected ${_expected}\n  got      ${_hash}")
            endif()
            set(${result} TRUE PARENT_SCOPE)
            return()
        endif()
        # A failed download leaves an empty or partial file.
        file(REMOVE "${arg_FILE}")
        list(GET _status 1 _error)
        string(REPLACE "\"" "" _error "${_error}")
        # The status says only that it was an HTTP error, the log which one.
        if(_log MATCHES "returned error: ([0-9]+)")
            string(APPEND _error ", HTTP ${CMAKE_MATCH_1}")
        endif()
        if(NOT _pause STREQUAL "last")
            message(STATUS "Downloading ${arg_NAME} failed (${_error}), trying again in ${_pause} s")
            execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep ${_pause})
        endif()
    endforeach()

    set(${result} FALSE PARENT_SCOPE)
    if(USDCC_REQUIRE_DOWNLOADS)
        message(FATAL_ERROR "Couldn't download ${arg_NAME} from ${arg_URL} (${_error}). "
                            "With -DUSDCC_REQUIRE_DOWNLOADS=OFF, usdcc builds without it.")
    endif()
    message(WARNING "Couldn't download ${arg_NAME} (${_error}); ${arg_WITHOUT}")
endfunction()
