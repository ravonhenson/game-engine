# Keep each upstream build's language settings and feature switches local.
if(ENGINE_BUILD_GRAPHICS AND ENGINE_BUILD_TOOLS)
    add_library(imgui STATIC imgui/imgui.cpp imgui/imgui_draw.cpp imgui/imgui_tables.cpp
        imgui/imgui_widgets.cpp)
    target_include_directories(imgui SYSTEM PUBLIC imgui)
    add_library(imgui_vulkan STATIC imgui/backends/imgui_impl_vulkan.cpp)
    target_link_libraries(imgui_vulkan PUBLIC imgui PRIVATE Vulkan::Vulkan)
endif()

if(ENGINE_BUILD_ANIMATION)
    # Only the selected runtime and builder translation units are vendored.
    file(GLOB_RECURSE ozz_sources CONFIGURE_DEPENDS ozz/src/*.cc)
    add_library(ozz STATIC ${ozz_sources})
    target_include_directories(ozz SYSTEM PUBLIC ozz/include PRIVATE ozz/src)
    set_target_properties(ozz PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF)
endif()

if(ENGINE_BUILD_PHYSICS)
    # Use the library's source list without the upstream project-wide compiler,
    # linker, instruction set and installation defaults.
    set(PHYSICS_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/jolt")
    include(jolt/Jolt/Jolt.cmake)
    target_include_directories(Jolt SYSTEM INTERFACE "${PHYSICS_REPO_ROOT}")
endif()
