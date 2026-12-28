set(ENGINE_GAME_PROJECT "" CACHE PATH "Optional game folder providing src/game.cpp")
if(ENGINE_GAME_PROJECT)
    set(game_source "${ENGINE_GAME_PROJECT}/src/game.cpp")
else()
    set(game_source default.cpp)
endif()
add_library(project_module STATIC "${game_source}")
target_include_directories(project_module PUBLIC .)
target_link_libraries(project_module PUBLIC engine_project)

add_executable(game_project main.cpp)
target_link_libraries(game_project PRIVATE project_module)

if(TARGET engine)
    add_library(project_view STATIC scene_view.cpp)
    target_include_directories(project_view PUBLIC .)
    target_link_libraries(project_view PUBLIC engine engine_project)
    add_executable(player player.cpp)
    target_link_libraries(player PRIVATE project_view project_module engine_runtime)

    # Play and export compile the same project source with identical include search paths.
    if(TARGET engine_tools OR ENGINE_GAME_PROJECT)
        add_library(project_shader_compiler STATIC surface_compiler.cpp)
        target_include_directories(project_shader_compiler PUBLIC .)
        target_link_libraries(project_shader_compiler PRIVATE engine_project)
        target_compile_definitions(project_shader_compiler PRIVATE
            SHADER_INCLUDE="${PROJECT_SOURCE_DIR}/engine/renderer/shaders"
            GLSLC="$<TARGET_FILE:Vulkan::glslc>")
    endif()

    if(ENGINE_GAME_PROJECT)
        add_executable(package_game EXCLUDE_FROM_ALL "${PROJECT_SOURCE_DIR}/tools/package/main.cpp")
        target_link_libraries(package_game PRIVATE project_module project_shader_compiler)
        add_dependencies(package_game player)
        target_compile_definitions(package_game PRIVATE
            GAME_PROJECT="${ENGINE_GAME_PROJECT}"
            PLAYER="$<TARGET_FILE:player>"
            SHADER_DIR="${PROJECT_BINARY_DIR}/shaders")
    endif()
endif()
