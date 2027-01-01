# Every file in Targets is one fuzzer. They find inputs that crash a decoder or a format, use memory in a wrong way, or never end.
# NSeedMaker makes the inputs to start with, so that there are no archives in the repository.

qt_add_library(NoAdZipFuzzTools STATIC Common/Inc/NFuzzInput.h Common/Src/NFuzzInput.cpp Common/Inc/NFuzzArchive.h Common/Src/NFuzzArchive.cpp)
target_include_directories(NoAdZipFuzzTools PUBLIC Common/Inc)
target_compile_options(NoAdZipFuzzTools PRIVATE -Wall -Wextra)
target_link_libraries(NoAdZipFuzzTools PUBLIC NoAdZipEngine)
target_precompile_headers(NoAdZipFuzzTools PRIVATE $<TARGET_PROPERTY:NoAdZipEngine,PRECOMPILE_HEADERS>)

set(seed_dir ${CMAKE_CURRENT_BINARY_DIR}/Seeds)
qt_add_executable(NSeedMaker NSeedMaker.cpp)
target_compile_options(NSeedMaker PRIVATE -Wall -Wextra)
target_link_libraries(NSeedMaker PRIVATE NoAdZipFuzzTools)
target_link_options(NSeedMaker PRIVATE -fsanitize=address,undefined)
target_precompile_headers(NSeedMaker PRIVATE $<TARGET_PROPERTY:NoAdZipEngine,PRECOMPILE_HEADERS>)
add_test(NAME MakeSeeds COMMAND NSeedMaker ${seed_dir})
set_tests_properties(MakeSeeds PROPERTIES FIXTURES_SETUP Seeds)

# LLVM-MinGW ships libFuzzer but its driver does not accept -fsanitize=fuzzer.
if(WIN32 AND MINGW)
    execute_process(COMMAND "${CMAKE_CXX_COMPILER}" --print-resource-dir
        OUTPUT_VARIABLE clang_resources OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    find_library(fuzzer_runtime NAMES clang_rt.fuzzer-x86_64
        PATHS "${clang_resources}/lib/windows" NO_DEFAULT_PATH REQUIRED)
endif()

add_custom_target(NoAdZipFuzzers DEPENDS NSeedMaker)
file(GLOB targets CONFIGURE_DEPENDS Targets/*.cpp)
foreach(target IN LISTS targets)
    get_filename_component(name ${target} NAME_WE)
    qt_add_executable(${name} ${target})
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE NoAdZipFuzzTools)
    if(WIN32 AND MINGW)
        target_link_libraries(${name} PRIVATE "${fuzzer_runtime}" psapi dbghelp)
    else()
        target_link_options(${name} PRIVATE -fsanitize=fuzzer)
    endif()
    target_precompile_headers(${name} PRIVATE $<TARGET_PROPERTY:NoAdZipEngine,PRECOMPILE_HEADERS>)
    add_dependencies(NoAdZipFuzzers ${name})
    # A short run that finds obvious mistakes. Use Fuzz/Run.sh to search for longer.
    set(seconds 20)
    if(name MATCHES "^N(AviFormat|VideoFormat|VideoLayout)Fuzz$")
        set(seconds 90)
    endif()
    add_test(NAME ${name} COMMAND ${name} -max_total_time=${seconds} -timeout=10 -rss_limit_mb=2048 ${seed_dir}/${name})
    set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED Seeds)
    # Inputs that crashed once. Fuzz/Keep.sh adds them.
    file(GLOB regressions CONFIGURE_DEPENDS Regressions/${name}/*)
    if(regressions)
        add_test(NAME ${name}Regressions COMMAND ${name} -timeout=10 -rss_limit_mb=2048 ${regressions})
    endif()
endforeach()

if(WIN32)
    get_filename_component(compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_property(fuzz_tests DIRECTORY PROPERTY TESTS)
    set_tests_properties(${fuzz_tests} PROPERTIES ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${compiler_bin};PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endif()
