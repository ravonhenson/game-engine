# Applications use the same GLSL interfaces and compiler as the built-in passes.
function(engine_compile_shaders target output_dir)
    set(outputs)
    foreach(source IN LISTS ARGN)
        cmake_path(ABSOLUTE_PATH source NORMALIZE)
        cmake_path(GET source FILENAME name)
        set(output "${output_dir}/${name}.spv")
        add_custom_command(
            OUTPUT "${output}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${output_dir}"
            COMMAND Vulkan::glslc -I "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/shaders"
                    -MD -MF "${output}.d" "${source}" -o "${output}"
            DEPENDS "${source}"
            DEPFILE "${output}.d"
            COMMENT "Compiling ${name}"
            VERBATIM)
        list(APPEND outputs "${output}")
    endforeach()
    add_custom_target(${target} DEPENDS ${outputs})
endfunction()

set(shader_output "${PROJECT_BINARY_DIR}/shaders")
engine_compile_shaders(shaders "${shader_output}"
    shaders/triangle.vert shaders/triangle.frag shaders/scene.vert shaders/scene.frag
    shaders/depth.vert shaders/pyramid.comp shaders/clusters.comp
    shaders/motion.vert shaders/motion.frag shaders/motion_sky.frag shaders/transparency.frag
    shaders/temporal.frag shaders/temporal_present.frag
    shaders/shadow.vert shaders/shadow_mask.vert shaders/shadow_mask.frag
    shaders/fullscreen.vert shaders/tone.frag shaders/antialias.frag shaders/cull.comp)

add_library(engine STATIC
    engine.cpp
    package.cpp
    vulkan/asset_cache.cpp
    vulkan/clusters.cpp
    vulkan/context.cpp
    vulkan/environment.cpp
    vulkan/frame_graph.cpp
    vulkan/instancing.cpp
    vulkan/passes.cpp
    vulkan/pipelines.cpp
    vulkan/profiler.cpp
    vulkan/resources.cpp
    vulkan/swapchain.cpp
    vulkan/temporal.cpp
    vulkan/vk_renderer.cpp)
target_include_directories(engine PUBLIC include PRIVATE .)
target_compile_definitions(engine PRIVATE SHADER_DIR="${shader_output}")
target_link_libraries(engine PUBLIC engine_scene engine_input engine_profiling engine_render_graph
    PRIVATE engine_asset_io engine_platform Vulkan::Vulkan)
add_dependencies(engine shaders)

# Low-level triangle and lifecycle tests opt into the backend API.
add_library(engine_vulkan INTERFACE)
target_include_directories(engine_vulkan INTERFACE .)
target_link_libraries(engine_vulkan INTERFACE engine engine_platform engine_assets)

if(TARGET imgui_vulkan)
    add_library(engine_overlay_renderer STATIC vulkan/overlay.cpp)
    target_include_directories(engine_overlay_renderer PUBLIC overlay)
    target_link_libraries(engine_overlay_renderer PRIVATE engine_vulkan imgui_vulkan)
endif()
