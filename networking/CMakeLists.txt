add_library(engine_udp STATIC udp.cpp clock.cpp)
target_include_directories(engine_udp PUBLIC include)
target_compile_features(engine_udp PUBLIC cxx_std_20)
