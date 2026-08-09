add_library(ares-headless-host STATIC headless-host.cpp headless-host.hpp md-debug-access.cpp md-debug-access.hpp)
add_library(ares::headless-host ALIAS ares-headless-host)

target_compile_definitions(ares-headless-host PUBLIC MIA_LIBRARY)
target_include_directories(ares-headless-host PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(ares-headless-host PUBLIC ares::ares ares::mia ares::nall)

add_executable(ares-probe ares-probe.cpp)
target_link_libraries(ares-probe PRIVATE ares::headless-host ares::nall)
ares_configure_executable(ares-probe)

add_executable(ares-mcpd ares-mcpd.cpp)
target_link_libraries(ares-mcpd PRIVATE ares::headless-host ares::nall)
ares_configure_executable(ares-mcpd)
