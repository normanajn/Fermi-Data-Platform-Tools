find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(CPPUNIT QUIET IMPORTED_TARGET cppunit)
endif()
if(NOT CPPUNIT_FOUND)
    message(WARNING "CppUnit not found: C++ unit tests disabled")
    return()
endif()

add_executable(fdp-unit-tests
    main.cpp
    test_config.cpp
    test_token.cpp
    test_location.cpp
    test_webdav_parse.cpp
    test_checksum.cpp
)
target_include_directories(fdp-unit-tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpp)
target_link_libraries(fdp-unit-tests PRIVATE FDP::fdp PkgConfig::CPPUNIT)
target_compile_definitions(fdp-unit-tests PRIVATE FDP_TEST_DATA="${PROJECT_SOURCE_DIR}/tests/data")
add_test(NAME fdp-unit-tests COMMAND fdp-unit-tests)

add_executable(fdp-c-api-tests test_c_api.c)
target_link_libraries(fdp-c-api-tests PRIVATE FDP::fdp)
add_test(NAME fdp-c-api-tests COMMAND fdp-c-api-tests)

if(FDP_BUILD_CLI)
    find_package(Python3 3.9 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        execute_process(COMMAND ${Python3_EXECUTABLE} -c "import pytest" RESULT_VARIABLE _no_pytest
                        OUTPUT_QUIET ERROR_QUIET)
        if(_no_pytest EQUAL 0)
            add_test(NAME fdp-cli-mock-tests
                     COMMAND ${CMAKE_COMMAND} -E env "FDP_PYTHONPATH=${CMAKE_BINARY_DIR}/python"
                             ${Python3_EXECUTABLE} -m pytest -q ${PROJECT_SOURCE_DIR}/tests/python
                             --bindir $<TARGET_FILE_DIR:fdp-ls>)
        else()
            message(STATUS "pytest not importable by ${Python3_EXECUTABLE}: CLI end-to-end tests not registered")
        endif()
    endif()
endif()
