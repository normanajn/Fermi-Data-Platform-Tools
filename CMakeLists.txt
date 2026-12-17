cmake_minimum_required(VERSION 3.20)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" FDP_VERSION LIMIT_COUNT 1)
# FDP Browser (Fermi-Data-Platform-GUI) targets macOS 14; build libfdp for the same.
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS version")
project(fermi-data-platform-tools VERSION ${FDP_VERSION} LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

if(WIN32)
    set(_fdp_xrootd_default OFF)
else()
    set(_fdp_xrootd_default ON)
endif()

option(FDP_SHARED "Build libfdp as a shared library (needed by the GUIs and the Python wheel)" ON)
option(FDP_BUILD_CLI "Build the fdp-* command-line tools" ON)
option(FDP_BUILD_PYTHON "Build the fdptools Python extension (pybind11)" OFF)
option(FDP_BUILD_TESTS "Build the CppUnit tests" ON)
option(FDP_WITH_XROOTD "XRootD backend (XrdCl); skipped with a warning if not found" ${_fdp_xrootd_default})
option(FDP_WITH_OPENMP "Parallel transfers with OpenMP (std::thread without it)" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
if(FDP_BUILD_TESTS)
    enable_testing()
endif()
if(WIN32)
    # Executables (CLIs, tests) next to fdp.dll so they find it at run time.
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    # windows.h arrives through curl.h and defines min/max as macros, which
    # breaks every std::min/std::max in the tree (core, storage, meta, cli).
    # Needed by all targets, not just fdp, so set it before any are declared.
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(SKBUILD AND WIN32)
    message(FATAL_ERROR "On Windows, Fermi-Data-Platform-Tools is supported through WSL2: run pip inside WSL.")
endif()

# ---------------------------------------------------------------- dependencies
find_package(CURL 7.62 REQUIRED)
find_package(OpenSSL 1.1.1 REQUIRED COMPONENTS Crypto SSL)
# BoostConfig.cmake where the distribution ships it; else CMake's FindBoost
# module (Amazon Linux 2023's boost-devel 1.75 has no CMake package files).
find_package(Boost 1.75 CONFIG QUIET COMPONENTS json program_options)
if(NOT Boost_FOUND)
    find_package(Boost 1.75 REQUIRED COMPONENTS json program_options)
endif()
find_package(yaml-cpp CONFIG REQUIRED)
if(TARGET yaml-cpp::yaml-cpp)
    set(FDP_YAML_TARGET yaml-cpp::yaml-cpp)
else()
    set(FDP_YAML_TARGET yaml-cpp)
endif()

set(FDP_HAVE_XROOTD OFF)
if(FDP_WITH_XROOTD)
    find_package(XRootD CONFIG QUIET)
    if(XRootD_FOUND AND TARGET XRootD::XrdCl)
        set(FDP_HAVE_XROOTD ON)
        message(STATUS "XRootD ${XRootD_VERSION}: XRootD backend enabled")
    else()
        message(WARNING "XRootD client not found: building without the root:// backend")
    endif()
endif()

set(FDP_HAVE_OPENMP OFF)
if(FDP_WITH_OPENMP)
    if(APPLE AND NOT OpenMP_ROOT)
        foreach(_p /opt/homebrew/opt/libomp /usr/local/opt/libomp)
            if(EXISTS "${_p}/include/omp.h")
                set(OpenMP_ROOT "${_p}")
                break()
            endif()
        endforeach()
    endif()
    find_package(OpenMP COMPONENTS CXX)
    if(OpenMP_CXX_FOUND)
        set(FDP_HAVE_OPENMP ON)
    else()
        message(STATUS "OpenMP not found: parallel transfers use std::thread")
    endif()
endif()

# ---------------------------------------------------------------- libfdp
if(FDP_SHARED)
    set(_fdp_lib_type SHARED)
else()
    set(_fdp_lib_type STATIC)
endif()
add_library(fdp ${_fdp_lib_type}
    src/cpp/core/bearer_env.cpp
    src/cpp/core/c_api.cpp
    src/cpp/core/cadir.cpp
    src/cpp/core/checksum.cpp
    src/cpp/core/client.cpp
    src/cpp/core/config.cpp
    src/cpp/core/diag.cpp
    src/cpp/core/error.cpp
    src/cpp/core/fdp_root.cpp
    src/cpp/core/format.cpp
    src/cpp/core/http.cpp
    src/cpp/core/json.cpp
    src/cpp/core/local_dest.cpp
    src/cpp/core/process.cpp
    src/cpp/core/token.cpp
    src/cpp/core/util.cpp
    src/cpp/globus/globus.cpp
    src/cpp/meta/amsc_metadata.cpp
    src/cpp/meta/metacat.cpp
    src/cpp/storage/location.cpp
    src/cpp/storage/tpc.cpp
    src/cpp/storage/webdav.cpp
    src/cpp/storage/xrootd.cpp
)
add_library(FDP::fdp ALIAS fdp)
target_compile_definitions(fdp PRIVATE FDP_BUILDING_LIBRARY FDP_VERSION_STRING="${PROJECT_VERSION}")
if(NOT FDP_SHARED)
    target_compile_definitions(fdp PUBLIC FDP_STATIC)
endif()
target_include_directories(fdp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(fdp PRIVATE CURL::libcurl OpenSSL::Crypto Boost::json Boost::headers ${FDP_YAML_TARGET})
if(UNIX AND NOT APPLE)
    # libcurl on OpenSSL: add the FDP root CA to its SSL_CTX (fdp_root.hpp).
    # macOS trusts that root, and its libcurl does not use our OpenSSL.
    target_compile_definitions(fdp PRIVATE FDP_HAVE_SSL_CTX)
    target_link_libraries(fdp PRIVATE OpenSSL::SSL)
endif()
if(FDP_HAVE_XROOTD)
    target_compile_definitions(fdp PRIVATE FDP_HAVE_XROOTD)
    target_link_libraries(fdp PRIVATE XRootD::XrdCl)
endif()
if(FDP_HAVE_OPENMP)
    target_link_libraries(fdp PRIVATE OpenMP::OpenMP_CXX)
else()   # std::thread instead (client.cpp)
    find_package(Threads REQUIRED)
    target_link_libraries(fdp PRIVATE Threads::Threads)
endif()
# Executables find libfdp next to them in the build tree and in ../lib once installed.
if(APPLE)
    set(CMAKE_INSTALL_RPATH "@loader_path/../${CMAKE_INSTALL_LIBDIR}")
elseif(UNIX)
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()
set_target_properties(fdp PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    POSITION_INDEPENDENT_CODE YES
)
if(NOT SKBUILD)   # a wheel cannot hold symbolic links: one unversioned library there
    set_target_properties(fdp PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR})
endif()
if(MSVC)
    # C4251/C4275 fire on every exported class holding a std:: member. Harmless
    # while the DLL and its callers share one runtime (vcpkg guarantees that),
    # and 673 of them would otherwise bury a real warning.
    target_compile_options(fdp PRIVATE /W3 /utf-8 /wd4251 /wd4275)
else()
    target_compile_options(fdp PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------- CLI tools
set(FDP_CLI_TOOLS fdp-ls fdp-cd fdp-pwd fdp-get fdp-put fdp-cp fdp-tree fdp-rm fdp-mkdir fdp-stat fdp-tpc fdp-meta fdp-globus fdp-token fdp-diag)
if(FDP_BUILD_CLI)
    add_library(fdp_cli_common STATIC src/cpp/cli/common_cli.cpp)
    target_link_libraries(fdp_cli_common PUBLIC FDP::fdp Boost::program_options Boost::json)
    foreach(_tool ${FDP_CLI_TOOLS})
        add_executable(${_tool} src/cpp/cli/${_tool}.cpp)
        target_link_libraries(${_tool} PRIVATE fdp_cli_common)
    endforeach()
endif()

# ---------------------------------------------------------------- Python
if(FDP_BUILD_PYTHON)
    find_package(Python3 3.9 COMPONENTS Interpreter Development.Module REQUIRED)
    find_package(pybind11 CONFIG REQUIRED)
    pybind11_add_module(_native MODULE python/bindings.cpp)
    target_link_libraries(_native PRIVATE FDP::fdp)
    # Build tree: assemble an importable package in <build>/python/fdptools.
    # The $<1:...> wrapper stops multi-config generators (Visual Studio, Xcode)
    # appending /$<CONFIG>, which would put _native a directory below the
    # __init__.py that imports it.
    set(_pydir ${CMAKE_BINARY_DIR}/python/fdptools)
    set_target_properties(_native PROPERTIES LIBRARY_OUTPUT_DIRECTORY $<1:${_pydir}>)
    if(APPLE)
        set_target_properties(_native PROPERTIES BUILD_RPATH "@loader_path;$<TARGET_FILE_DIR:fdp>")
    endif()
    file(GLOB _pysrc ${CMAKE_CURRENT_SOURCE_DIR}/src/fdptools/*.py)
    foreach(_f ${_pysrc})
        get_filename_component(_n ${_f} NAME)
        configure_file(${_f} ${_pydir}/${_n} COPYONLY)
    endforeach()
    if(SKBUILD)
        # Wheel: ship libfdp next to the extension.
        set_target_properties(_native PROPERTIES INSTALL_RPATH "$<IF:$<PLATFORM_ID:Darwin>,@loader_path,$ORIGIN>")
        install(TARGETS _native LIBRARY DESTINATION fdptools RUNTIME DESTINATION fdptools)
        if(FDP_SHARED)
            install(TARGETS fdp LIBRARY DESTINATION fdptools RUNTIME DESTINATION fdptools)
        endif()
        if(FDP_BUILD_CLI)   # started by fdptools._cli
            set_target_properties(${FDP_CLI_TOOLS} PROPERTIES
                INSTALL_RPATH "$<IF:$<PLATFORM_ID:Darwin>,@loader_path/..,$ORIGIN/..>")
            install(TARGETS ${FDP_CLI_TOOLS} RUNTIME DESTINATION fdptools/bin)
        endif()
    endif()
endif()

# ---------------------------------------------------------------- tests
if(FDP_BUILD_TESTS)
    add_subdirectory(tests/cpp)
endif()

# ---------------------------------------------------------------- install
if(NOT SKBUILD)
    install(TARGETS fdp EXPORT fdpTargets
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    )
    install(DIRECTORY src/include/fdp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    if(FDP_BUILD_CLI)
        install(TARGETS ${FDP_CLI_TOOLS} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
    file(GLOB _man1 "${CMAKE_CURRENT_SOURCE_DIR}/man/man1/*.1")
    file(GLOB _man3 "${CMAKE_CURRENT_SOURCE_DIR}/man/man3/*.3")
    install(FILES ${_man1} DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
    install(FILES ${_man3} DESTINATION ${CMAKE_INSTALL_MANDIR}/man3)
    install(FILES man/man7/fdp-completion.7 DESTINATION ${CMAKE_INSTALL_MANDIR}/man7)
    # Shell completion: zsh loads _fdp from site-functions; bash-completion
    # loads completions/<command> on first use, so the script goes in once per tool.
    install(FILES completions/zsh/_fdp DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions)
    if(FDP_BUILD_CLI)
        foreach(_tool ${FDP_CLI_TOOLS})
            install(FILES completions/bash/fdp DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions
                    RENAME ${_tool})
        endforeach()
    endif()
    install(FILES config/fdp.yaml DESTINATION ${CMAKE_INSTALL_DATADIR}/fdp)
    install(FILES COPYING DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fdp-tools)

    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/fdp-config-version.cmake
        VERSION ${PROJECT_VERSION}
        COMPATIBILITY SameMinorVersion
    )
    configure_package_config_file(
        cmake/fdp-config.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/fdp-config.cmake
        INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/fdp
    )
    install(EXPORT fdpTargets FILE fdp-targets.cmake NAMESPACE FDP:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/fdp)
    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/fdp-config.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/fdp-config-version.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/fdp
    )
endif()

message(STATUS "fdp ${PROJECT_VERSION}: xrootd=${FDP_HAVE_XROOTD} openmp=${FDP_HAVE_OPENMP} cli=${FDP_BUILD_CLI} python=${FDP_BUILD_PYTHON} tests=${FDP_BUILD_TESTS}")
