find_package(Qt6 REQUIRED COMPONENTS Network NetworkAuth LinguistTools)

include(FetchContent)
FetchContent_Declare(QtKeychain # 0.18.0
        URL https://codeload.github.com/frankosterfeld/qtkeychain/tar.gz/e86bc3cbb50b172be61ed857803a372412b6ad85
        URL_HASH SHA256=a3364fe6b33b6272fc451788b44186e15b866d7afee42d67a5052df02de05ec2
        EXCLUDE_FROM_ALL)
block()
    set(BUILD_TRANSLATIONS OFF)
    set(USE_CREDENTIAL_STORE ON)
    # Keep the Credential Manager target name used by earlier Hanvi releases.
    set(USE_COMPAT_NAMING_SCHEME ON)
    FetchContent_MakeAvailable(QtKeychain)
endblock()
FetchContent_GetProperties(QtKeychain SOURCE_DIR _qtkeychain_source)
configure_file("${_qtkeychain_source}/COPYING" "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.qtkeychain" COPYONLY)
set(HANVI_QTKEYCHAIN_LICENSE "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.qtkeychain" PARENT_SCOPE)

set(HANVI_BUILD_NUMBER "0" CACHE STRING "Rolling desktop release build number")
set(HANVI_BUILD_COMMIT "" CACHE STRING "Commit SHA of the desktop build")
if (NOT HANVI_BUILD_NUMBER MATCHES "^(0|[1-9][0-9]*)$" OR NOT HANVI_BUILD_COMMIT MATCHES "^[0-9a-fA-F]*$")
    message(FATAL_ERROR "Invalid Hanvi build number or commit SHA")
endif ()
set_source_files_properties(components/update_dialog.cpp PROPERTIES COMPILE_DEFINITIONS
        "HANVI_BUILD_NUMBER=${HANVI_BUILD_NUMBER};HANVI_BUILD_COMMIT=\"${HANVI_BUILD_COMMIT}\"")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/hanvi-build.txt" CONTENT "${HANVI_BUILD_NUMBER}\n")
set(HANVI_BUILD_MARKER "${CMAKE_CURRENT_BINARY_DIR}/hanvi-build.txt" PARENT_SCOPE)

add_executable(Hanvi WIN32
        main.cpp
        resources.qrc
        app/app.cpp
        app/app.h
        app/appearance.cpp
        app/appearance.h
        app/desktop_io.cpp
        app/desktop_io.h
        app/update_install.cpp
        app/update_install.h
        app/recent_novels.h
        components/appearancedialog.cpp
        components/appearancedialog.h
        components/appearancedialog.ui
        components/hanvitabbar.h
        components/mainwindow.cpp
        components/mainwindow.h
        components/mainwindow.ui
        components/mainwindow_actions.cpp
        components/mainwindow_chrome.cpp
        components/mainwindow_reading.cpp
        components/mainwindow_fixes.cpp
        components/novel_fixes_dialog.ui
        components/mainwindow_contents.cpp
        components/contents_dialog.ui
        components/recent_novels.cpp
        components/dictpopup.cpp
        components/dictpopup.h
        components/dictpopup.ui
        components/namesetsmanager.cpp
        components/namesetsmanager.h
        components/namesetsmanager.ui
        components/rulepopup.cpp
        components/rulepopup.h
        components/rulepopup.ui
        components/namesetchooser.cpp
        components/namesetchooser.h
        components/namesetchooser.ui
        components/documents/document_session.cpp
        components/documents/document_session.h
        components/documents/token_canvas.cpp
        components/documents/token_canvas.h
        components/loader.h
        components/chipdelegate.h
        components/chiplist.h
        components/findbar.cpp
        components/findbar.h
        components/findbar.ui
        components/entrieseditor.cpp
        components/entrieseditor.h
        components/entrieseditor.ui
        components/historydialog.cpp
        components/historydialog.h
        components/drive_sync_dialog.cpp
        components/drive_sync_dialog.h
        components/drive_sync_dialog.ui
        components/update_dialog.cpp
        components/update_dialog.h
        components/update_dialog.ui
)

target_include_directories(Hanvi PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/components"
)

qt_add_translations(Hanvi
        TS_FILES translations/hanvi_vi.ts
        NO_GENERATE_PLURALS_TS_FILE
        RESOURCE_PREFIX "/i18n"
        LUPDATE_OPTIONS -locations none
)

# The Qt distribution does not provide a Vietnamese Widgets catalog.
qt_add_lrelease(
        TS_FILES translations/qt_widgets_vi.ts
        QM_FILES_OUTPUT_VARIABLE qt_widgets_qm
)
qt_add_resources(Hanvi "qt_widgets_translations"
        PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}"
        FILES ${qt_widgets_qm}
)

set_target_properties(Hanvi PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

target_link_libraries(Hanvi PRIVATE
        CoreLogic
        HanviDriveCodec
        libzstd_static
        Qt::Core
        Qt::Gui
        Qt::Widgets
        Qt::Concurrent
        Qt::Network
        Qt::NetworkAuth
        qt6keychain
        hanvi_flags
        $<$<PLATFORM_ID:Windows>:dwmapi>
        $<$<PLATFORM_ID:Windows>:advapi32>
)

if (LINUX)
    # QtKeychain loads libsecret on demand, so it need not be present at startup.
    target_link_options(Hanvi PRIVATE "LINKER:--as-needed")
endif ()

if (WIN32)
    target_sources(Hanvi PRIVATE resources/icon.rc)
    # MSVC's linker embeds the manifest itself; MinGW needs it as a resource.
    if (MSVC)
        target_sources(Hanvi PRIVATE resources/app.manifest)
    else ()
        target_sources(Hanvi PRIVATE resources/manifest.rc)
    endif ()
endif ()

