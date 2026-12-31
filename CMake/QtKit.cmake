# Toolchain file that finds an installed Qt kit and the compiler version that kit was built with.
# CMakePresets.json only sets QT_KIT (mingw_64, gcc_64, ...). Everything else is decided here.
#
# Qt is searched in the QT_ROOT environment variable, then /Qt on each drive, ~/Qt, and /opt/Qt.
# The newest version wins. The result is cached, so after installing a new Qt,
# run cmake --fresh --preset <name> to search again.

# Qt for 64-bit ARM has kits with other names. On macOS, one kit covers both processors.
if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    if(QT_KIT STREQUAL "gcc_64")
        set(QT_KIT gcc_arm64)
    elseif(QT_KIT STREQUAL "mingw_64")
        # There is no MinGW kit. The MSVC kit works with Clang (LLVM and the Visual Studio C++ tools must be installed).
        set(QT_KIT msvc2022_arm64)
        set(CMAKE_CXX_COMPILER clang++)
    endif()
endif()

if(NOT QT_KIT_DIR)
    set(qt_roots "$ENV{QT_ROOT}")
    if(CMAKE_HOST_WIN32)
        list(APPEND qt_roots C:/Qt D:/Qt E:/Qt F:/Qt "$ENV{USERPROFILE}/Qt")
    else()
        list(APPEND qt_roots "$ENV{HOME}/Qt" /opt/Qt)
    endif()

    set(best_version 0)
    foreach(root IN LISTS qt_roots)
        if(root STREQUAL "")
            continue()
        endif()
        file(TO_CMAKE_PATH "${root}" root)
        file(GLOB kits "${root}/6.*/${QT_KIT}")
        foreach(kit IN LISTS kits)
            cmake_path(GET kit PARENT_PATH version_dir)
            cmake_path(GET version_dir FILENAME version)
            if(version VERSION_GREATER best_version AND EXISTS "${kit}/lib/cmake/Qt6")
                set(best_version ${version})
                set(QT_KIT_DIR "${kit}" CACHE PATH "Qt kit folder" FORCE)
                set(QT_KIT_ROOT "${root}" CACHE PATH "Qt install folder" FORCE)
            endif()
        endforeach()
    endforeach()

    if(QT_KIT_DIR)
        message(STATUS "Qt kit: ${QT_KIT_DIR}")
    elseif(CMAKE_HOST_WIN32)
        message(FATAL_ERROR "Could not find the Qt ${QT_KIT} kit. Set the QT_ROOT environment variable to the Qt install folder (for example, E:/Dev/Qt).")
    else()
        message(STATUS "No Qt ${QT_KIT} kit found, looking for the system Qt")
    endif()
endif()

# On Windows, use the MinGW installed with Qt (Tools). Others on PATH, such as msys64, may not match Qt.
if(CMAKE_HOST_WIN32 AND QT_KIT MATCHES "mingw" AND NOT QT_KIT_COMPILER)
    if(QT_KIT STREQUAL "llvm-mingw_64")
        set(compiler_id CLANG)
        set(tool_prefix llvm-mingw)
        set(compiler_exe clang++.exe)
    else()
        set(compiler_id GCC)
        set(tool_prefix mingw)
        set(compiler_exe g++.exe)
    endif()

    # Example: QT_GCC_MAJOR_VERSION = 15 -> Tools/mingw15*_64
    file(STRINGS "${QT_KIT_DIR}/mkspecs/qconfig.pri" version_line REGEX "^QT_${compiler_id}_MAJOR_VERSION")
    string(REGEX MATCH "[0-9]+" compiler_major "${version_line}")
    file(GLOB compilers "${QT_KIT_ROOT}/Tools/${tool_prefix}${compiler_major}*_64/bin/${compiler_exe}")
    if(NOT compiler_major OR NOT compilers)
        message(FATAL_ERROR "No compiler matching ${QT_KIT_DIR} (${tool_prefix} ${compiler_major}) in ${QT_KIT_ROOT}/Tools. Install it with the Qt Maintenance Tool.")
    endif()
    list(SORT compilers COMPARE NATURAL ORDER DESCENDING)
    list(GET compilers 0 compiler)
    set(QT_KIT_COMPILER "${compiler}" CACHE FILEPATH "Compiler matching the Qt kit" FORCE)
endif()

if(QT_KIT_DIR)
    list(PREPEND CMAKE_PREFIX_PATH "${QT_KIT_DIR}")
    # If Ninja is not on PATH, use the one installed with Qt.
    find_program(QT_KIT_NINJA NAMES ninja PATHS "${QT_KIT_ROOT}/Tools/Ninja" REQUIRED)
endif()

if(QT_KIT_COMPILER)
    set(CMAKE_CXX_COMPILER "${QT_KIT_COMPILER}")
    # g++ looks for libwinpthread-1.dll from its own folder on PATH. Put that folder first:
    # through ENV while configuring, and through a batch file that starts Ninja while building.
    cmake_path(GET QT_KIT_COMPILER PARENT_PATH compiler_dir)
    cmake_path(NATIVE_PATH compiler_dir compiler_dir)
    set(ENV{PATH} "${compiler_dir};$ENV{PATH}")
    if(NOT CMAKE_MAKE_PROGRAM)
        set(ninja_wrapper "${CMAKE_BINARY_DIR}/ninja.bat")
        cmake_path(NATIVE_PATH QT_KIT_NINJA ninja_native)
        file(WRITE "${ninja_wrapper}" "@set \"PATH=${compiler_dir};%PATH%\"\n@\"${ninja_native}\" %*\n")
        set(CMAKE_MAKE_PROGRAM "${ninja_wrapper}" CACHE FILEPATH "Batch file that sets PATH and starts Ninja" FORCE)
    endif()
endif()

# Use the same result in the small projects CMake builds to test the compiler (try_compile).
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES QT_KIT QT_KIT_DIR QT_KIT_ROOT QT_KIT_COMPILER QT_KIT_NINJA)
