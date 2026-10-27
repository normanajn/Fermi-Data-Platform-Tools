find_package(Qt6 6.2 REQUIRED COMPONENTS Widgets Test)
set(CMAKE_AUTOMOC ON)

add_library(fdp_qt_lib STATIC
    Job.cpp
    JsonTree.cpp
    TransferQueue.cpp
    RemoteBrowser.cpp
    MetadataPanel.cpp
    MetaCatBrowser.cpp
    DeclareDialog.cpp
    TokenStatusWidget.cpp
    SettingsDialog.cpp
    MainWindow.cpp
)
target_include_directories(fdp_qt_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fdp_qt_lib PUBLIC FDP::fdp Qt6::Widgets)
set_target_properties(fdp_qt_lib PROPERTIES AUTOMOC ON)

qt_add_executable(fdp-qt WIN32 MACOSX_BUNDLE main.cpp)
target_link_libraries(fdp-qt PRIVATE fdp_qt_lib)
set_target_properties(fdp-qt PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME "FDP Transfer"
    MACOSX_BUNDLE_GUI_IDENTIFIER "gov.fnal.fdp.qt"
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
)
# Installed RPATH: libfdp from <prefix>/lib (the bundle's executable is three
# levels below <prefix> in fdp-qt.app/Contents/MacOS, not one), plus the
# directories it was linked from outside the system paths, e.g. a private
# Qt in ~/Qt (aqtinstall).
if(APPLE)
    set_target_properties(fdp-qt PROPERTIES INSTALL_RPATH "@executable_path/../../../${CMAKE_INSTALL_LIBDIR}")
endif()
set_target_properties(fdp-qt PROPERTIES INSTALL_RPATH_USE_LINK_PATH ON)
install(TARGETS fdp-qt BUNDLE DESTINATION . RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(FDP_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test Network)   # Network: free ports for the mock server (tests only)
    add_executable(fdp-qt-tests test_qt.cpp)
    target_link_libraries(fdp-qt-tests PRIVATE fdp_qt_lib Qt6::Test Qt6::Network)
    # The RemoteBrowser test runs the mock dCache (tests/python) when a Python is configured.
    if(Python3_EXECUTABLE)
        target_compile_definitions(fdp-qt-tests PRIVATE FDP_TEST_PYTHON="${Python3_EXECUTABLE}"
                                   FDP_TEST_MOCK_DCACHE="${PROJECT_SOURCE_DIR}/tests/python/mock_dcache.py")
    endif()
    add_test(NAME fdp-qt-tests COMMAND fdp-qt-tests -platform offscreen)
endif()
