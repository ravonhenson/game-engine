# The planet editor. Everything a game would also need is in engine/planet.
find_package(Threads REQUIRED)
set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders")
engine_compile_shaders(globe_shaders "${output}" globe.frag space_resolve.frag)
add_executable(globe main.cpp orbit.cpp panel.cpp view.cpp walk.cpp)
add_dependencies(globe globe_shaders)
target_compile_definitions(globe PRIVATE GLOBE_SHADER_DIR="${output}/")
target_link_libraries(globe PRIVATE engine_planet_view engine_planet_region engine_runtime
    engine_tools Threads::Threads)
