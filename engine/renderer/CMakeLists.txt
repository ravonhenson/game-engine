set(shader_output "${PROJECT_BINARY_DIR}/shaders")
foreach(name IN ITEMS triangle.vert triangle.frag scene.vert scene.frag)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${name}")
    set(output "${shader_output}/${name}.spv")
    add_custom_command(
        OUTPUT "${output}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${shader_output}"
        COMMAND Vulkan::glslc "${source}" -o "${output}"
        DEPENDS "${source}"
        COMMENT "Compiling ${name}"
        VERBATIM)
    list(APPEND spirv_files "${output}")
endforeach()
add_custom_target(shaders DEPENDS ${spirv_files})

add_library(engine STATIC vulkan/vk_renderer.cpp vulkan/resources.cpp)
target_include_directories(engine PUBLIC include PRIVATE .)
target_compile_definitions(engine PRIVATE SHADER_DIR="${shader_output}")
target_link_libraries(engine PUBLIC engine_input engine_math engine_profiling PRIVATE engine_assets engine_platform Vulkan::Vulkan)
add_dependencies(engine shaders)

# Low-level triangle and lifecycle tests opt into the backend API.
add_library(engine_vulkan INTERFACE)
target_include_directories(engine_vulkan INTERFACE .)
target_link_libraries(engine_vulkan INTERFACE engine engine_platform)
