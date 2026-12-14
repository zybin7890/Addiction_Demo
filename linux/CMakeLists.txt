cmake_minimum_required(VERSION 3.20)
project(addiction_demo_4_22 VERSION 4.22.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)

set(ADDICTION_CXX_FLAGS -std=c++26 -m64 -O2 -Wall -Wextra)

add_library(addiction_core STATIC
    src/launcher.cpp
)
target_include_directories(addiction_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_features(addiction_core PUBLIC cxx_std_26)
target_compile_options(addiction_core PUBLIC ${ADDICTION_CXX_FLAGS})

add_executable(addiction-demo-4.22
    src/cli_main.cpp
)
target_link_libraries(addiction-demo-4.22 PRIVATE addiction_core)
target_compile_options(addiction-demo-4.22 PRIVATE ${ADDICTION_CXX_FLAGS})

add_executable(addiction-demo-4.22-gui
    src/gui_main.cpp
)
target_link_libraries(addiction-demo-4.22-gui PRIVATE addiction_core PkgConfig::GTK3)
target_compile_options(addiction-demo-4.22-gui PRIVATE ${ADDICTION_CXX_FLAGS})

enable_testing()
add_executable(test_launcher
    tests/test_launcher.cpp
)
target_link_libraries(test_launcher PRIVATE addiction_core)
target_compile_options(test_launcher PRIVATE ${ADDICTION_CXX_FLAGS})

add_test(NAME test_launcher COMMAND test_launcher)
add_test(
    NAME test_cli_self_test
    COMMAND $<TARGET_FILE:addiction-demo-4.22> --self-test
)
add_test(
    NAME test_cli_version
    COMMAND $<TARGET_FILE:addiction-demo-4.22> --version
)
add_test(
    NAME test_gui_version
    COMMAND $<TARGET_FILE:addiction-demo-4.22-gui> --version
)
add_test(
    NAME test_gui_self_test
    COMMAND $<TARGET_FILE:addiction-demo-4.22-gui> --self-test
)

install(TARGETS addiction-demo-4.22 addiction-demo-4.22-gui
    RUNTIME DESTINATION bin
)
install(FILES packaging/addiction-demo-4.22.desktop
    DESTINATION share/applications
)
install(FILES packaging/addiction-demo-4.22.png
    DESTINATION share/pixmaps
)
