cmake_minimum_required(VERSION 3.20)
project(addiction_demo_4_22 VERSION 4.22.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_SKIP_RPATH ON)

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
target_link_options(addiction-demo-4.22-gui PRIVATE LINKER:--as-needed)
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
install(FILES packaging/copyright
    DESTINATION share/doc/addiction-demo-4.22
)
install(FILES README.md
    DESTINATION share/doc/addiction-demo-4.22
)
install(DIRECTORY packaging/profiles
    DESTINATION share/addiction-demo-4.22
)

add_test(NAME test_gui_headless COMMAND ${CMAKE_COMMAND} -E env --unset=DISPLAY
    --unset=WAYLAND_DISPLAY GDK_BACKEND=x11 $<TARGET_FILE:addiction-demo-4.22-gui> --self-test)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME test_slim_installed_layout COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_import.py $<TARGET_FILE:addiction-demo-4.22> --slim-only)
    add_test(NAME test_cli_import COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_import.py $<TARGET_FILE:addiction-demo-4.22>)
    find_program(SEVEN_ZIP NAMES 7z 7za 7zz)
    if(SEVEN_ZIP)
        add_test(NAME test_cli_archives COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_import.py $<TARGET_FILE:addiction-demo-4.22> ${SEVEN_ZIP})
    endif()
endif()
