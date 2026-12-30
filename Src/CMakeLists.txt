# Collects everything in Src/<layer>/Inc and Src/<layer>/Src.
# New files are picked up automatically by the next build.
file(GLOB app_sources CONFIGURE_DEPENDS main.cpp */Inc/*.h */Src/*.cpp)
file(GLOB app_include_dirs CONFIGURE_DEPENDS */Inc)

qt_add_executable(NoAdZip ${app_sources})
if(WIN32)
    target_sources(NoAdZip PRIVATE NoAdZip.rc)
endif()
target_include_directories(NoAdZip PRIVATE ${app_include_dirs})
target_compile_definitions(NoAdZip PRIVATE NOADZIP_VERSION="${PROJECT_VERSION}")
target_compile_options(NoAdZip PRIVATE -Wall -Wextra)
# Standard headers are included only here. Add newly used ones to this list.
target_precompile_headers(NoAdZip PRIVATE
    <atomic>
    <cstdlib>
    <functional>
    <initializer_list>
    <memory>
    <mutex>
    <shared_mutex>
    <utility>
    <vector>
)

# Res/... is available in the app as :/Res/...
file(GLOB_RECURSE app_resources CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/Res/*)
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
target_link_libraries(NoAdZip PRIVATE Qt6::Widgets Qt6::Svg)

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
qt_generate_deploy_app_script(${deploy_args})
install(SCRIPT ${deploy_script})
