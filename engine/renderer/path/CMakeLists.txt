# Offline reference renderer. No window, graphics API or hardware ray tracing required.
find_package(Threads REQUIRED)
add_library(engine_path_tracer STATIC
    scene.cpp world.cpp bvh.cpp surface.cpp environment_sampling.cpp bsdf.cpp
    integrator.cpp path_tracer.cpp probe_fill.cpp probe_placement.cpp)
target_include_directories(engine_path_tracer PUBLIC include)
target_link_libraries(engine_path_tracer PUBLIC engine_assets engine_probes PRIVATE Threads::Threads)
target_compile_features(engine_path_tracer PUBLIC cxx_std_20)
