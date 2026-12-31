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

add_custom_target(NoAdZipFuzzers DEPENDS NSeedMaker)
file(GLOB targets CONFIGURE_DEPENDS Targets/*.cpp)
foreach(target IN LISTS targets)
    get_filename_component(name ${target} NAME_WE)
    qt_add_executable(${name} ${target})
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    target_link_libraries(${name} PRIVATE NoAdZipFuzzTools)
    target_link_options(${name} PRIVATE -fsanitize=fuzzer)
    target_precompile_headers(${name} PRIVATE $<TARGET_PROPERTY:NoAdZipEngine,PRECOMPILE_HEADERS>)
    add_dependencies(NoAdZipFuzzers ${name})
    # A short run that finds obvious mistakes. Use Fuzz/Run.sh to search for longer.
    add_test(NAME ${name} COMMAND ${name} -max_total_time=20 -timeout=10 -rss_limit_mb=2048 ${seed_dir}/${name})
    set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED Seeds)
    # Inputs that crashed once. Fuzz/Keep.sh adds them.
    file(GLOB regressions CONFIGURE_DEPENDS Regressions/${name}/*)
    if(regressions)
        add_test(NAME ${name}Regressions COMMAND ${name} -timeout=10 -rss_limit_mb=2048 ${regressions})
    endif()
endforeach()
