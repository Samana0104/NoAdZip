# 설치된 Qt 키트와, 그 키트를 빌드한 것과 같은 버전의 컴파일러를 찾는 툴체인 파일.
# CMakePresets.json 이 QT_KIT(mingw_64, gcc_64 …)만 정해 주고 나머지는 여기서 정한다.
#
# Qt 설치 폴더는 환경 변수 QT_ROOT → 각 드라이브의 /Qt → ~/Qt → /opt/Qt 에서 찾고,
# 여러 버전이 있으면 가장 높은 것을 쓴다. 고른 결과는 캐시에 남으므로
# Qt를 새로 설치한 뒤에는 cmake --fresh --preset <이름> 으로 다시 찾는다.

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
                set(QT_KIT_DIR "${kit}" CACHE PATH "Qt 키트 폴더" FORCE)
                set(QT_KIT_ROOT "${root}" CACHE PATH "Qt 설치 폴더" FORCE)
            endif()
        endforeach()
    endforeach()

    if(QT_KIT_DIR)
        message(STATUS "Qt 키트: ${QT_KIT_DIR}")
    elseif(CMAKE_HOST_WIN32)
        message(FATAL_ERROR "Qt ${QT_KIT} 키트를 찾지 못했다. Qt 설치 폴더를 환경 변수 QT_ROOT 로 알려 준다. (예: E:/Dev/Qt)")
    else()
        message(STATUS "Qt ${QT_KIT} 키트가 없어 시스템에 설치된 Qt를 찾는다")
    endif()
endif()

# Windows 의 MinGW 는 Qt 와 함께 설치된 것(Tools)을 쓴다. PATH 에 있는 msys64 등은 Qt 와 맞지 않을 수 있다.
if(CMAKE_HOST_WIN32 AND NOT QT_KIT_COMPILER)
    if(QT_KIT STREQUAL "llvm-mingw_64")
        set(compiler_id CLANG)
        set(tool_prefix llvm-mingw)
        set(compiler_exe clang++.exe)
    else()
        set(compiler_id GCC)
        set(tool_prefix mingw)
        set(compiler_exe g++.exe)
    endif()

    # 예: QT_GCC_MAJOR_VERSION = 15  →  Tools/mingw15*_64
    file(STRINGS "${QT_KIT_DIR}/mkspecs/qconfig.pri" version_line REGEX "^QT_${compiler_id}_MAJOR_VERSION")
    string(REGEX MATCH "[0-9]+" compiler_major "${version_line}")
    file(GLOB compilers "${QT_KIT_ROOT}/Tools/${tool_prefix}${compiler_major}*_64/bin/${compiler_exe}")
    if(NOT compiler_major OR NOT compilers)
        message(FATAL_ERROR "${QT_KIT_DIR} 와 맞는 컴파일러(${tool_prefix} ${compiler_major})가 ${QT_KIT_ROOT}/Tools 에 없다. Qt Maintenance Tool 에서 설치한다.")
    endif()
    list(SORT compilers COMPARE NATURAL ORDER DESCENDING)
    list(GET compilers 0 compiler)
    set(QT_KIT_COMPILER "${compiler}" CACHE FILEPATH "Qt 키트와 맞는 컴파일러" FORCE)
endif()

if(QT_KIT_DIR)
    list(PREPEND CMAKE_PREFIX_PATH "${QT_KIT_DIR}")
    # Ninja 가 PATH 에 없으면 Qt 와 함께 설치된 것을 쓴다.
    find_program(QT_KIT_NINJA NAMES ninja PATHS "${QT_KIT_ROOT}/Tools/Ninja" REQUIRED)
endif()

if(QT_KIT_COMPILER)
    set(CMAKE_CXX_COMPILER "${QT_KIT_COMPILER}")
    # g++ 은 자기 폴더의 libwinpthread-1.dll 을 PATH 에서 찾는다. 구성할 때는 ENV 로,
    # 빌드할 때는 PATH 를 잡고 Ninja 를 부르는 배치 파일로 그 폴더를 앞에 둔다.
    cmake_path(GET QT_KIT_COMPILER PARENT_PATH compiler_dir)
    cmake_path(NATIVE_PATH compiler_dir compiler_dir)
    set(ENV{PATH} "${compiler_dir};$ENV{PATH}")
    if(NOT CMAKE_MAKE_PROGRAM)
        set(ninja_wrapper "${CMAKE_BINARY_DIR}/ninja.bat")
        cmake_path(NATIVE_PATH QT_KIT_NINJA ninja_native)
        file(WRITE "${ninja_wrapper}" "@set \"PATH=${compiler_dir};%PATH%\"\n@\"${ninja_native}\" %*\n")
        set(CMAKE_MAKE_PROGRAM "${ninja_wrapper}" CACHE FILEPATH "PATH 를 잡고 Ninja 를 부르는 배치 파일" FORCE)
    endif()
endif()

# 컴파일러 검사용 작은 프로젝트(try_compile)에서도 같은 결과를 쓴다.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES QT_KIT QT_KIT_DIR QT_KIT_ROOT QT_KIT_COMPILER QT_KIT_NINJA)
