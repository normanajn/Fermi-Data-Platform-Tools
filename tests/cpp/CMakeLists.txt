# C ABI test: plain C, no test framework needed.
add_executable(fdp-c-api-tests test_c_api.c)
target_link_libraries(fdp-c-api-tests PRIVATE FDP::fdp)
add_test(NAME fdp-c-api-tests COMMAND fdp-c-api-tests)

# Driven by the pytest suite: API calls the CLIs do not expose (pre-set cancel
# flags) and a stand-in for htgettoken that records its argv.  Next to the CLIs.
add_executable(fdp-test-helper test_helper.cpp)
target_link_libraries(fdp-test-helper PRIVATE FDP::fdp)
set_target_properties(fdp-test-helper PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# End-to-end CLI / Python tests against the mock servers (pytest).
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

# CppUnit: pkg-config (Linux/macOS), else plain library/header lookup (vcpkg on Windows).
set(_cppunit_target "")
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(CPPUNIT QUIET IMPORTED_TARGET cppunit)
    if(CPPUNIT_FOUND)
        set(_cppunit_target PkgConfig::CPPUNIT)
    endif()
endif()
if(NOT _cppunit_target)
    find_path(CPPUNIT_INCLUDE_DIR cppunit/TestCase.h)
    find_library(CPPUNIT_LIBRARY NAMES cppunit cppunit_dll)
    if(CPPUNIT_INCLUDE_DIR AND CPPUNIT_LIBRARY)
        add_library(fdp_cppunit INTERFACE)
        target_include_directories(fdp_cppunit INTERFACE ${CPPUNIT_INCLUDE_DIR})
        target_link_libraries(fdp_cppunit INTERFACE ${CPPUNIT_LIBRARY})
        set(_cppunit_target fdp_cppunit)
    endif()
endif()
if(NOT _cppunit_target)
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
    test_security.cpp
)
target_include_directories(fdp-unit-tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpp)
target_link_libraries(fdp-unit-tests PRIVATE FDP::fdp ${_cppunit_target})
target_compile_definitions(fdp-unit-tests PRIVATE FDP_TEST_DATA="${PROJECT_SOURCE_DIR}/tests/data")
add_test(NAME fdp-unit-tests COMMAND fdp-unit-tests)
