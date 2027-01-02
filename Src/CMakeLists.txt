# Collects everything in the Inc and Src folders of each layer. Core has layers of its own inside, up to two folders deep.
# New files are picked up automatically by the next build.
# Layers without a UI go into a static library, so that the tests can use them without the app.
set(app_layers App Ui)
file(GLOB include_dirs CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} */Inc Core/*/Inc Core/*/*/Inc)
foreach(include_dir IN LISTS include_dirs)
    cmake_path(GET include_dir PARENT_PATH layer)
    file(GLOB layer_sources CONFIGURE_DEPENDS ${layer}/Inc/*.h ${layer}/Src/*.cpp)
    if(layer IN_LIST app_layers)
        list(APPEND app_sources ${layer_sources})
        list(APPEND app_include_dirs ${include_dir})
    else()
        list(APPEND engine_sources ${layer_sources})
        list(APPEND engine_include_dirs ${include_dir})
    endif()
endforeach()

qt_add_library(NoAdZipEngine STATIC ${engine_sources})
target_include_directories(NoAdZipEngine PUBLIC ${engine_include_dirs})
target_compile_definitions(NoAdZipEngine PUBLIC NOADZIP_VERSION="${PROJECT_VERSION}")
# Without contraction, 3D models come out the same on every processor.
target_compile_options(NoAdZipEngine PRIVATE -Wall -Wextra -ffp-contract=off)
target_link_libraries(NoAdZipEngine PUBLIC Qt6::Core)
if(WIN32)
    target_compile_definitions(NoAdZipEngine PUBLIC NOMINMAX)   # windows.h must not replace std::min and std::max
    if(MINGW)
        target_compile_options(NoAdZipEngine PRIVATE -Wa,-mbig-obj)   # NFormatRegistry has too many sections for the usual object files
    endif()
elseif(APPLE)
    target_link_libraries(NoAdZipEngine PRIVATE iconv)   # CP949 names; part of libc on Linux
endif()
# Standard headers are included only here. Add newly used ones to this list.
target_precompile_headers(NoAdZipEngine PRIVATE
    <algorithm>
    <array>
    <atomic>
    <bit>
    <charconv>
    <chrono>
    <cmath>
    <complex>
    <condition_variable>
    <cstdlib>
    <cstring>
    <deque>
    <exception>
    <functional>
    <future>
    <initializer_list>
    <limits>
    <list>
    <map>
    <memory>
    <mutex>
    <numbers>
    <numeric>
    <optional>
    <ranges>
    <shared_mutex>
    <span>
    <string_view>
    <thread>
    <type_traits>
    <unordered_map>
    <utility>
    <vector>
)

qt_add_executable(NoAdZip main.cpp ${app_sources})
if(WIN32)
    target_sources(NoAdZip PRIVATE NoAdZip.rc)
    # Windows shows these in the properties of the file.
    set_source_files_properties(NoAdZip.rc PROPERTIES COMPILE_DEFINITIONS
        "VERSION_MAJOR=${PROJECT_VERSION_MAJOR};VERSION_MINOR=${PROJECT_VERSION_MINOR};VERSION_PATCH=${PROJECT_VERSION_PATCH}")
endif()
target_include_directories(NoAdZip PRIVATE ${app_include_dirs})
target_compile_options(NoAdZip PRIVATE -Wall -Wextra)
target_precompile_headers(NoAdZip PRIVATE $<TARGET_PROPERTY:NoAdZipEngine,PRECOMPILE_HEADERS>)

# Res/... is available in the app as :/Res/...
file(GLOB_RECURSE engine_resources CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/Res/Data/* ${PROJECT_SOURCE_DIR}/Res/Locale/*)
qt_add_resources(NoAdZipEngine engine_res
    PREFIX /
    BASE ${PROJECT_SOURCE_DIR}
    FILES ${engine_resources}
)
file(GLOB_RECURSE app_resources CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/Res/Icons/* ${PROJECT_SOURCE_DIR}/Res/Style/*)
qt_add_resources(NoAdZip app_res
    PREFIX /
    BASE ${PROJECT_SOURCE_DIR}
    FILES ${app_resources}
)

set_target_properties(NoAdZip PROPERTIES
    AUTOUIC_SEARCH_PATHS ${PROJECT_SOURCE_DIR}/Design   # ui_NMainWindow.h ← Design/NMainWindow.ui
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    MACOSX_BUNDLE ON
    WIN32_EXECUTABLE $<NOT:$<CONFIG:Debug>>   # keep the console in Debug to see qDebug output
)
target_link_libraries(NoAdZip PRIVATE NoAdZipEngine Qt6::Widgets Qt6::Svg)

# Deploy: cmake --workflow --preset dist  (output: build/dist on Windows, build/<os>-dist on Linux and macOS)
# Collects the executable, Qt libraries, and plugins so the app runs on PCs without Qt.
set(deploy_args TARGET NoAdZip OUTPUT_SCRIPT deploy_script NO_TRANSLATIONS)
if(WIN32)
    install(TARGETS NoAdZip RUNTIME DESTINATION .)
    install(CODE "set(QT_DEPLOY_BIN_DIR .)")   # put DLLs next to the executable, not in bin
    list(APPEND deploy_args DEPLOY_TOOL_OPTIONS
        --no-opengl-sw
        --no-system-dxc-compiler
        --skip-plugin-types tls,networkinformation,generic   # leave out unused plugins
        --exclude-plugins qpdf
    )
else()
    # Linux: bin/NoAdZip + lib/, macOS: NoAdZip.app
    install(TARGETS NoAdZip BUNDLE DESTINATION . RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(DIRECTORY ${PROJECT_SOURCE_DIR}/Licenses DESTINATION .)
install(FILES ${PROJECT_SOURCE_DIR}/LICENSE DESTINATION .)
qt_generate_deploy_app_script(${deploy_args})
install(SCRIPT ${deploy_script})
