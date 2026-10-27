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
    add_executable(fdp-qt-tests test_qt.cpp)
    target_link_libraries(fdp-qt-tests PRIVATE fdp_qt_lib Qt6::Test)
    add_test(NAME fdp-qt-tests COMMAND fdp-qt-tests -platform offscreen)
endif()
