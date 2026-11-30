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

# Application icon (master: data/icon/fdp-v2.icns).  macOS: the .icns in the
# bundle's Resources; Windows: fdp-qt.rc embeds data/icon/fdp-v2.ico; all
# platforms: PNGs in the Qt resource :/icons for QApplication::setWindowIcon
# (Linux title bar / task bar, which have no bundle icon).
set(FDP_QT_ICNS ${PROJECT_SOURCE_DIR}/data/icon/fdp-v2.icns)
set_source_files_properties(${FDP_QT_ICNS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set(FDP_QT_PLATFORM_SOURCES)
if(APPLE)
    list(APPEND FDP_QT_PLATFORM_SOURCES ${FDP_QT_ICNS})
elseif(WIN32)
    list(APPEND FDP_QT_PLATFORM_SOURCES fdp-qt.rc)
endif()
qt_add_executable(fdp-qt WIN32 MACOSX_BUNDLE main.cpp ${FDP_QT_PLATFORM_SOURCES})
target_link_libraries(fdp-qt PRIVATE fdp_qt_lib)
qt_add_resources(fdp-qt "fdp_qt_icons" PREFIX "/"
    FILES icons/fdp-16.png icons/fdp-32.png icons/fdp-128.png icons/fdp-256.png icons/fdp-512.png)
set_target_properties(fdp-qt PROPERTIES
    MACOSX_BUNDLE_ICON_FILE fdp-v2.icns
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

# Qt loads its platform plugin from platforms\ next to the exe. vcpkg's applocal
# step copies the Qt DLLs but no plugins, so without this fdp-qt cannot start and
# fdp-qt-tests (-platform offscreen) hangs on the "no platform plugin" abort.
if(WIN32)
    foreach(plugin IN ITEMS QWindowsIntegrationPlugin:platforms QOffscreenIntegrationPlugin:platforms
                            QModernWindowsStylePlugin:styles)
        string(REPLACE ":" ";" plugin "${plugin}")
        list(GET plugin 0 target)
        list(GET plugin 1 subdir)
        if(TARGET Qt6::${target})
            add_custom_command(TARGET fdp-qt POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:fdp-qt>/${subdir}"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:Qt6::${target}>"
                        "$<TARGET_FILE_DIR:fdp-qt>/${subdir}/")
        endif()
    endforeach()
endif()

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
