cmake_minimum_required(VERSION 3.24)
project(engine LANGUAGES C CXX OBJCXX)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Vulkan REQUIRED COMPONENTS glslc)

# GLSL -> SPIR-V at build time
set(SHADER_SOURCES shaders/triangle.vert shaders/triangle.frag)
set(SHADER_OUTPUT_DIR ${CMAKE_BINARY_DIR}/shaders)
foreach(source IN LISTS SHADER_SOURCES)
    get_filename_component(name ${source} NAME)
    set(output ${SHADER_OUTPUT_DIR}/${name}.spv)
    add_custom_command(
        OUTPUT ${output}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_OUTPUT_DIR}
        COMMAND Vulkan::glslc ${CMAKE_SOURCE_DIR}/${source} -o ${output}
        DEPENDS ${source}
        COMMENT "Compiling ${source}")
    list(APPEND SPIRV_FILES ${output})
endforeach()
add_custom_target(shaders DEPENDS ${SPIRV_FILES})

add_library(engine STATIC
    src/render/vulkan/vk_renderer.cpp
)
target_include_directories(engine PUBLIC include PRIVATE src)
target_link_libraries(engine PUBLIC Vulkan::Vulkan)

if(APPLE)
    target_sources(engine PRIVATE src/platform/macos/platform_macos.mm)
    target_compile_options(engine PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(engine PUBLIC "-framework Cocoa" "-framework QuartzCore")
else()
    message(FATAL_ERROR "Only macOS is implemented so far")
endif()

add_executable(triangle examples/triangle.cpp)
target_include_directories(triangle PRIVATE src)  # until engine.h wraps the internals
target_link_libraries(triangle PRIVATE engine)
target_compile_definitions(engine PRIVATE SHADER_DIR="${SHADER_OUTPUT_DIR}")
add_dependencies(engine shaders)
