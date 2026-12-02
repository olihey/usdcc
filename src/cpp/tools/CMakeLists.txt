# usdcc.tools — SelectTool/MoveTool/RotateTool/ScaleTool (milestone M5).
# Deliberately kept free of Qt Widgets/GL (see tool.h) — the viewport turns a
# Tool's GizmoGeometry output into actual draw calls, and only usdcc_usd_ui
# (not this target) needs Qt.
add_library(usdcc_tools SHARED
    include/usdcc/tools/gizmo_shapes.h
    include/usdcc/tools/move_tool.h
    include/usdcc/tools/rotate_tool.h
    include/usdcc/tools/scale_tool.h
    include/usdcc/tools/select_tool.h
    include/usdcc/tools/tool.h
    include/usdcc/tools/tool_set.h
    include/usdcc/tools/transform_gizmo_tool.h
    src/gizmo_shapes.cpp
    src/move_tool.cpp
    src/rotate_tool.cpp
    src/scale_tool.cpp
    src/select_tool.cpp
    src/tool_set.cpp
    src/transform_gizmo_tool.cpp
)
target_include_directories(usdcc_tools PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
# SYSTEM: OpenUSD's headers don't report usdcc's warnings (cmake/modules/UsdccWarnings.cmake).
target_include_directories(usdcc_tools SYSTEM PUBLIC ${PXR_INCLUDE_DIRS})
# usdcc_usd (Qt-free too) for the shared transform-op maths and value access.
target_link_libraries(usdcc_tools PUBLIC usdcc_core usdcc_usd ${PXR_LIBRARIES})
usdcc_export_library(usdcc_tools)
usdcc_precompile_headers(usdcc_tools usd_pch.h)
