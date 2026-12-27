# usdcc.mcp — the MCP server AI clients see the app through (docs/in-progress/MCP.md): HTTP by
# hand on Qt Network, JSON-RPC, the queue to the main thread, Settings > AI, and the mark in the status bar. The
# tools are Python, in src/python/usdcc/mcp.py.
#
# In the app like the scripting libraries, and with stubs where there is no Python.
add_library(usdcc_mcp STATIC
    include/usdcc/mcp/client_mark.h
    include/usdcc/mcp/mcp_server.h
    include/usdcc/mcp/mcp_service.h
    src/client_mark.cpp
    src/http_server.cpp
    src/http_server.h
    src/mcp_server.cpp
    src/mcp_service.cpp
    src/protocol.cpp
    src/protocol.h
    src/python_tools.cpp
    src/python_tools.h
)
target_include_directories(usdcc_mcp PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(usdcc_mcp PUBLIC usdcc_core usdcc_scripting Qt6::Core Qt6::Widgets PRIVATE usdcc_scripting_app Qt6::Network)
if(USDCC_PYTHON_FOUND)
    find_package(pybind11 REQUIRED)
    target_include_directories(usdcc_mcp SYSTEM PRIVATE "${USDCC_PYTHON_INCLUDE_DIR}")
    target_link_libraries(usdcc_mcp PRIVATE pybind11::headers)
    target_compile_definitions(usdcc_mcp PRIVATE USDCC_HAS_PYTHON=1)
else()
    target_compile_definitions(usdcc_mcp PRIVATE USDCC_HAS_PYTHON=0)
endif()
