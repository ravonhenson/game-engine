add_executable(triangle triangle.cpp)
target_link_libraries(triangle PRIVATE engine_vulkan)

foreach(app IN ITEMS playground gatehouse windward zine)
    add_executable(${app} ${app}.cpp)
    target_link_libraries(${app} PRIVATE engine)
    target_compile_definitions(${app} PRIVATE ASSET_DIR="${PROJECT_SOURCE_DIR}/assets/"
        BUILD_CONFIG="$<CONFIG>" BUILD_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")
endforeach()

set(sandbox_shaders "${CMAKE_CURRENT_BINARY_DIR}/shaders")
engine_compile_shaders(sandbox_spirv "${sandbox_shaders}"
    shaders/toon.frag shaders/toon_resolve.frag shaders/unlit.frag
    shaders/zine.frag shaders/zine_resolve.frag)

add_library(sandbox_styles INTERFACE)
add_dependencies(sandbox_styles sandbox_spirv)
target_include_directories(sandbox_styles INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(sandbox_styles INTERFACE SANDBOX_SHADER_DIR="${sandbox_shaders}/")
target_link_libraries(windward PRIVATE sandbox_styles)
target_link_libraries(zine PRIVATE sandbox_styles)
