# Src/<주체>/Inc, Src/<주체>/Src 를 통째로 수집한다.
# 새 파일을 추가하면 다음 빌드에 자동으로 포함된다.
file(GLOB app_sources CONFIGURE_DEPENDS main.cpp */Inc/*.h */Src/*.cpp)
file(GLOB app_include_dirs CONFIGURE_DEPENDS */Inc)

qt_add_executable(NoAdZip ${app_sources})
target_include_directories(NoAdZip PRIVATE ${app_include_dirs})
target_compile_definitions(NoAdZip PRIVATE NOADZIP_VERSION="${PROJECT_VERSION}")
target_compile_options(NoAdZip PRIVATE -Wall -Wextra)
# 표준 헤더는 여기서만 include 한다. 새로 쓰는 표준 헤더는 이 목록에 추가한다.
target_precompile_headers(NoAdZip PRIVATE
    <atomic>
    <cstdlib>
    <functional>
    <memory>
    <mutex>
    <shared_mutex>
    <utility>
    <vector>
)

# Res/... 는 앱 안에서 :/Res/... 로 읽는다.
file(GLOB_RECURSE app_resources CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/Res/*)
qt_add_resources(NoAdZip app_res
    PREFIX /
    BASE ${PROJECT_SOURCE_DIR}
    FILES ${app_resources}
)

set_target_properties(NoAdZip PROPERTIES
    AUTOUIC_SEARCH_PATHS ${PROJECT_SOURCE_DIR}/Design   # ui_NMainWindow.h ← Design/NMainWindow.ui
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
    WIN32_EXECUTABLE $<NOT:$<CONFIG:Debug>>   # Debug 에서는 qDebug 를 볼 콘솔을 남긴다
)
target_link_libraries(NoAdZip PRIVATE Qt6::Widgets)

# 배포: cmake --install <빌드 폴더>  (결과는 build/dist)
# 실행 파일 옆에 Qt DLL과 플러그인을 모아 Qt가 없는 PC에서도 실행되게 한다.
install(TARGETS NoAdZip RUNTIME DESTINATION .)
install(DIRECTORY ${PROJECT_SOURCE_DIR}/Licenses DESTINATION .)
qt_generate_deploy_app_script(
    TARGET NoAdZip
    OUTPUT_SCRIPT deploy_script
    NO_TRANSLATIONS
    DEPLOY_TOOL_OPTIONS
        --no-opengl-sw
        --skip-plugin-types tls,networkinformation,generic   # 쓰지 않는 플러그인은 뺀다
        --exclude-plugins qpdf
)
install(CODE "set(QT_DEPLOY_BIN_DIR .)")   # DLL도 bin이 아니라 실행 파일 옆에 둔다
install(SCRIPT ${deploy_script})
