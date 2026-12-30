cmake_minimum_required(VERSION 3.21)
project(NoAdZip VERSION 0.1 LANGUAGES CXX)

# Install to build/dist by default. Program Files needs administrator rights.
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX ${PROJECT_SOURCE_DIR}/build/dist CACHE PATH "Install folder" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Svg)
qt_standard_project_setup(REQUIRES 6.8)

add_subdirectory(Src)
