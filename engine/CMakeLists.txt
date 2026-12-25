add_library(engine_input INTERFACE)
target_include_directories(engine_input INTERFACE input/include)

add_library(engine_assets STATIC assets/mesh.cpp)
target_include_directories(engine_assets PUBLIC assets/include PRIVATE "${PROJECT_SOURCE_DIR}/third_party")

add_library(engine_platform STATIC platform/macos/platform_macos.mm)
target_include_directories(engine_platform PUBLIC platform/include)
target_compile_options(engine_platform PRIVATE -fobjc-arc)
target_link_libraries(engine_platform
    PUBLIC engine_input Vulkan::Vulkan
    PRIVATE "-framework Cocoa" "-framework QuartzCore" "-framework ImageIO")

add_subdirectory(renderer)
