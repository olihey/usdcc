# usdcc's addition to Cycles' build (docs/CYCLES_NODES.md section 3): a program that
# writes Cycles' shader node types as JSON. deps/usd-plugins/cycles.py copies this folder
# to src/usdcc_nodes in the Cycles checkout, adds it after src/hydra, and runs the
# program; only what it writes reaches the pack. Linked as Cycles' standalone program is.

set(INC
  ..
)

set(LIB
  cycles_device
  cycles_kernel
  cycles_scene
  cycles_session
  cycles_bvh
  cycles_subd
  cycles_graph
  cycles_util
)

if(CYCLES_STANDALONE_REPOSITORY)
  list(APPEND LIB extern_sky)
else()
  list(APPEND LIB bf_intern_sky)
endif()

cycles_external_libraries_append(LIB)

include_directories(${INC})

add_executable(usdcc_cycles_nodes cycles_nodes_json.cpp)
target_link_libraries(usdcc_cycles_nodes PRIVATE ${LIB})
if(APPLE)
  # The Metal device's code links against these frameworks, as Cycles' own programs do.
  target_link_libraries(usdcc_cycles_nodes PRIVATE "-framework Foundation" "-framework Metal" "-framework IOKit")
endif()
