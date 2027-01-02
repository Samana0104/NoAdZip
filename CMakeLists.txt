cmake_minimum_required(VERSION 3.21)
project(NoAdZip VERSION 0.4.0 LANGUAGES CXX)

# Install to build/dist by default. Program Files needs administrator rights.
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX ${PROJECT_SOURCE_DIR}/build/dist CACHE PATH "Install folder" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Svg)
qt_standard_project_setup(REQUIRES 6.8)

option(NOADZIP_TESTS "Build the tests" OFF)
if(NOT EXISTS ${PROJECT_SOURCE_DIR}/Tests/CMakeLists.txt)
    set(NOADZIP_TESTS OFF) # the repository does not contain the tests
endif()
option(NOADZIP_FUZZ "Build the fuzzers (needs Clang, see the preset linux-fuzz)" OFF)
if(NOADZIP_TESTS OR NOADZIP_FUZZ)
    enable_testing()
endif()

add_subdirectory(Src)
if(NOADZIP_TESTS)
    add_subdirectory(Tests)
endif()
if(NOADZIP_FUZZ)
    add_subdirectory(Fuzz)
endif()
