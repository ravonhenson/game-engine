add_executable(triangle triangle.cpp)
target_link_libraries(triangle PRIVATE engine_vulkan)

add_executable(playground playground.cpp)
target_link_libraries(playground PRIVATE engine)
target_compile_definitions(playground PRIVATE ASSET_DIR="${PROJECT_SOURCE_DIR}/assets/")
target_compile_definitions(playground PRIVATE BUILD_CONFIG="$<CONFIG>"
    BUILD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
