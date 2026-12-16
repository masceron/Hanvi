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
set(HANVI_UPDATE_PUBLIC_KEY "$ENV{HANVI_UPDATE_PUBLIC_KEY}" CACHE STRING "Trusted Ed25519 update public key in hex")
if (NOT HANVI_BUILD_NUMBER MATCHES "^(0|[1-9][0-9]*)$" OR NOT HANVI_BUILD_COMMIT MATCHES "^[0-9a-fA-F]*$")
    message(FATAL_ERROR "Invalid Hanvi build number or commit SHA")
endif ()
set_source_files_properties(components/update_dialog.cpp PROPERTIES COMPILE_DEFINITIONS
        "HANVI_BUILD_NUMBER=${HANVI_BUILD_NUMBER};HANVI_BUILD_COMMIT=\"${HANVI_BUILD_COMMIT}\";HANVI_UPDATE_PUBLIC_KEY=\"${HANVI_UPDATE_PUBLIC_KEY}\"")
if (NOT HANVI_UPDATE_PUBLIC_KEY STREQUAL "")
    string(LENGTH "${HANVI_UPDATE_PUBLIC_KEY}" _key_length)
    if (NOT _key_length EQUAL 64 OR NOT HANVI_UPDATE_PUBLIC_KEY MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "HANVI_UPDATE_PUBLIC_KEY must be a 64-digit lowercase hex Ed25519 public key")
    endif ()
    FetchContent_Declare(HanviMonocypher
            URL https://monocypher.org/download/monocypher-4.0.3.tar.gz
            URL_HASH SHA512=40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965
            SOURCE_SUBDIR hanvi-no-build)
    FetchContent_MakeAvailable(HanviMonocypher)
    add_library(hanvi_update_crypto STATIC
            "${hanvimonocypher_SOURCE_DIR}/src/monocypher.c"
            "${hanvimonocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c")
    set_target_properties(hanvi_update_crypto PROPERTIES AUTOMOC OFF AUTORCC OFF AUTOUIC OFF)
    target_include_directories(hanvi_update_crypto SYSTEM PUBLIC
            "${hanvimonocypher_SOURCE_DIR}/src" "${hanvimonocypher_SOURCE_DIR}/src/optional")
    configure_file("${hanvimonocypher_SOURCE_DIR}/LICENCE.md" "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.monocypher" COPYONLY)
    set(HANVI_MONOCYPHER_LICENSE "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.monocypher" PARENT_SCOPE)
endif ()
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
        components/two_line_item_delegate.h
        components/recent_novels.cpp
        components/recent_novels_dialog.ui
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
        components/drive_novels.cpp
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
if (TARGET hanvi_update_crypto)
    target_link_libraries(Hanvi PRIVATE hanvi_update_crypto)
    set_property(SOURCE components/update_dialog.cpp APPEND PROPERTY COMPILE_DEFINITIONS HANVI_VERIFY_UPDATES)
endif ()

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

