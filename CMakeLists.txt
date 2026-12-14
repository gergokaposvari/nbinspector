cmake_minimum_required(VERSION 3.21)
project(nbinspect LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Concurrent Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB nbinspect_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM nbinspect_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(nbinspect_core STATIC ${nbinspect_sources})
target_include_directories(nbinspect_core PUBLIC src)
target_link_libraries(nbinspect_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus Qt6::Concurrent)
target_compile_options(nbinspect_core PUBLIC -Wall -Wextra)

add_executable(nbinspect src/main.cpp src/resources.qrc)
target_link_libraries(nbinspect PRIVATE nbinspect_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(nbinspect_tests tests/nbinspect_tests.cpp src/resources.qrc)
target_link_libraries(nbinspect_tests PRIVATE nbinspect_core Qt6::Test)
add_test(NAME nbinspect_tests COMMAND nbinspect_tests)
set_tests_properties(nbinspect_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

option(NBINSPECT_UV_TESTS "Run the real uv and IPython integration test" OFF)
if(NBINSPECT_UV_TESTS)
  add_executable(nbinspect_kernel_tests tests/kernel_tests.cpp src/resources.qrc)
  target_link_libraries(nbinspect_kernel_tests PRIVATE nbinspect_core Qt6::Test)
  add_test(NAME nbinspect_kernel_tests COMMAND nbinspect_kernel_tests)
  set_tests_properties(nbinspect_kernel_tests PROPERTIES TIMEOUT 90)
endif()

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS nbinspect RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/nbinspect.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/nbinspect.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/nbinspect)
