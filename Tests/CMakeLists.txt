find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

qt_add_library(NoAdZipTestTools STATIC Common/Inc/NArchiveRunner.h Common/Src/NArchiveRunner.cpp Common/Inc/NFileTree.h Common/Src/NFileTree.cpp)
target_include_directories(NoAdZipTestTools PUBLIC Common/Inc)
target_compile_options(NoAdZipTestTools PRIVATE -Wall -Wextra)
target_compile_definitions(NoAdZipTestTools PUBLIC TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Data")
target_link_libraries(NoAdZipTestTools PUBLIC NoAdZipEngine Qt6::Test)
target_precompile_headers(NoAdZipTestTools PRIVATE $<TARGET_PROPERTY:NoAdZipEngine,PRECOMPILE_HEADERS>)

# Every file in Suites is one program, so that ctest can run them at the same time.
file(GLOB suites CONFIGURE_DEPENDS Suites/*.cpp)
foreach(suite IN LISTS suites)
    get_filename_component(name ${suite} NAME_WE)
    qt_add_executable(${name} ${suite})
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE NoAdZipTestTools)
    target_precompile_headers(${name} PRIVATE $<TARGET_PROPERTY:NoAdZipEngine,PRECOMPILE_HEADERS>)
    add_test(NAME ${name} COMMAND ${name})
    if(WIN32)
        # The DLLs of Qt and the compiler
        get_filename_component(compiler_dir ${CMAKE_CXX_COMPILER} DIRECTORY)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${compiler_dir};PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
    endif()
endforeach()
