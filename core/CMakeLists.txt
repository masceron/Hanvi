include(FetchContent)

option(HANVI_BUILD_OPENCC_DICTIONARIES "Generate OpenCC .ocd2 dictionary files with host tools" ON)
if (CMAKE_CROSSCOMPILING)
    set(HANVI_BUILD_OPENCC_DICTIONARIES OFF CACHE BOOL "" FORCE)
endif ()

set(_opencc_patch_cmd "")
if (NOT HANVI_BUILD_OPENCC_DICTIONARIES)
    set(_opencc_patch_script "${CMAKE_CURRENT_BINARY_DIR}/patch_opencc_data.cmake")
    file(WRITE "${_opencc_patch_script}"
            "file(WRITE \"data/CMakeLists.txt\" \"add_custom_target(Dictionaries COMMENT \\\"OpenCC dictionaries disabled for cross-compilation\\\")\\n\")\n"
    )
    set(_opencc_patch_cmd PATCH_COMMAND ${CMAKE_COMMAND} -P "${_opencc_patch_script}")
endif ()

set(_opencc_revision origin/master)
set(_opencc_shallow TRUE)
if (NOT "$ENV{HANVI_OPENCC_REVISION}" STREQUAL "")
    # CI resolves master once so the PGO key and both builds use the same source.
    set(_opencc_revision "$ENV{HANVI_OPENCC_REVISION}")
    set(_opencc_shallow FALSE)
endif ()
FetchContent_Declare(OpenCC
        GIT_REPOSITORY https://github.com/BYVoid/OpenCC.git
        GIT_TAG        ${_opencc_revision}
        GIT_SHALLOW    ${_opencc_shallow}
        EXCLUDE_FROM_ALL
        ${_opencc_patch_cmd})

set(BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ENABLE_GTEST OFF CACHE BOOL "" FORCE)
set(ENABLE_BENCHMARK OFF CACHE BOOL "" FORCE)
set(ENABLE_DARTS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(OPENCC_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(OpenCC)

if (COMPILER_RUNTIMES AND TARGET Dictionaries)
    set(_opencc_tools_stamp "${opencc_BINARY_DIR}/src/tools/runtimes.stamp")
    add_custom_command(
            OUTPUT "${_opencc_tools_stamp}"
            DEPENDS ${COMPILER_RUNTIMES}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${COMPILER_RUNTIMES} "${opencc_BINARY_DIR}/src/tools"
            COMMAND ${CMAKE_COMMAND} -E touch "${_opencc_tools_stamp}"
            VERBATIM)
    add_custom_target(copy_compiler_runtimes_to_opencc DEPENDS "${_opencc_tools_stamp}")
    add_dependencies(Dictionaries copy_compiler_runtimes_to_opencc)
endif ()

set(HANVI_OPENCC_DATA_DIR "" CACHE PATH "Prebuilt OpenCC .ocd2 dictionaries, for cross-compiled builds")
if (HANVI_BUILD_OPENCC_DICTIONARIES)
    set(_ocd2_dir "${opencc_BINARY_DIR}/data")
else ()
    set(_ocd2_dir "${HANVI_OPENCC_DATA_DIR}")
endif ()
set(OPENCC_CONFIG_FILE "${opencc_SOURCE_DIR}/data/config/t2s.json" CACHE INTERNAL "OpenCC config path")
set(OPENCC_DATA_FILES "${opencc_SOURCE_DIR}/data/config/t2s.json")
foreach (_dict TSPhrases TSCharacters TSCharactersExt CJK_Compatibility_Ideographs)
    list(APPEND OPENCC_DATA_FILES "${_ocd2_dir}/${_dict}.ocd2")
endforeach ()
set(OPENCC_DATA_FILES "${OPENCC_DATA_FILES}" PARENT_SCOPE)

# ---- SQLite ------------------------------------------------------------------
if (NOT TARGET sqlite3)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/sqlite3" "${CMAKE_CURRENT_BINARY_DIR}/sqlite3")
    set(hanvi_bundled_sqlite TRUE)
endif ()

# ---- CoreLogic ---------------------------------------------------------------
add_library(CoreLogic STATIC
        converter.h          converter.cpp
        token_consumer.h     token_consumer.cpp
        db.h                 db.cpp
        dict.h               dict.cpp
        history.h            history.cpp
        io.h                 io.cpp
        structures.h         structures.cpp
        aligned_document.h   aligned_document.cpp
        unicode_utils.h      sqlite_helper.h
)
set_target_properties(CoreLogic PROPERTIES AUTOMOC OFF AUTORCC OFF AUTOUIC OFF)

target_include_directories(CoreLogic PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/.."
)
target_include_directories(CoreLogic SYSTEM PUBLIC
        "${opencc_SOURCE_DIR}/src"
        "${opencc_BINARY_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/../3rdparty/sqlite3"
)
target_compile_definitions(CoreLogic PUBLIC Opencc_BUILT_AS_STATIC)
if (hanvi_bundled_sqlite)
    target_compile_definitions(CoreLogic PRIVATE HANVI_SQLITE_DEFAULT_FOREIGN_KEYS)
endif ()
target_link_libraries(CoreLogic
        PUBLIC  sqlite3
        PRIVATE libopencc hanvi_flags
)

if (HANVI_BUILD_DESKTOP OR EMSCRIPTEN)
    FetchContent_Declare(Zstd
            GIT_REPOSITORY https://github.com/meta/zstd.git
            GIT_TAG        v1.6.0
            GIT_SHALLOW    TRUE
            SOURCE_SUBDIR  build/cmake
            EXCLUDE_FROM_ALL)

    set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ZSTD_BUILD_DICTBUILDER OFF CACHE BOOL "" FORCE)
    set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(Zstd)

    configure_file("${zstd_SOURCE_DIR}/LICENSE" "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.zstd" COPYONLY)
    set(HANVI_ZSTD_LICENSE "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.zstd" PARENT_SCOPE)

    add_library(HanviDriveCodec STATIC drive_codec.cpp drive_codec.h)
    target_include_directories(HanviDriveCodec PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
    target_link_libraries(HanviDriveCodec PRIVATE libzstd_static hanvi_flags)
endif ()

