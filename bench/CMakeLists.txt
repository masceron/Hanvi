add_executable(HanviBench bench.cpp)

set_target_properties(HanviBench PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

target_link_libraries(HanviBench PRIVATE
        CoreLogic
        hanvi_flags
)
if (WIN32)
    target_link_libraries(HanviBench PRIVATE psapi)
endif ()

# Greedy vs Ranked segmentation on a text; see segdiff.cpp.
add_executable(HanviSegDiff segdiff.cpp)
set_target_properties(HanviSegDiff PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_link_libraries(HanviSegDiff PRIVATE CoreLogic hanvi_flags)
add_dependencies(HanviSegDiff HanviBench)

add_custom_command(TARGET HanviBench POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:HanviBench>/opencc"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OPENCC_DATA_FILES} "$<TARGET_FILE_DIR:HanviBench>/opencc"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PROJECT_SOURCE_DIR}/dict.db" "$<TARGET_FILE_DIR:HanviBench>"
        VERBATIM)
if (TARGET Dictionaries)
    add_dependencies(HanviBench Dictionaries)
endif ()

if (HANVI_PGO_TRAINING)
    set(_raw_profile "${CMAKE_BINARY_DIR}/pgo/bench.profraw")
    set(_profile_env "LLVM_PROFILE_FILE=${_raw_profile}")
    set(_training_args "${HANVI_PGO_TRAINING}")
    if (EMSCRIPTEN)
        set(_training_script "${CMAKE_CURRENT_SOURCE_DIR}/wasm_pgo.js")
        target_link_options(HanviBench PRIVATE -sENVIRONMENT=node -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1
                -lnodefs.js "SHELL:--pre-js \"${_training_script}\"")
        set_property(TARGET HanviBench APPEND PROPERTY LINK_DEPENDS "${_training_script}")
        set(_raw_profile "${CMAKE_BINARY_DIR}/bench.profraw")
        set(_profile_env "HANVI_PGO_CORPUS=${HANVI_PGO_TRAINING}")
        set(_training_args --dict /dict.db --opencc /opencc/t2s.json /train)
    endif ()
    add_custom_target(PgoProfile
            COMMAND ${CMAKE_COMMAND} -E rm -f "${_raw_profile}"
            COMMAND ${CMAKE_COMMAND} -E env "${_profile_env}"
                    ${CMAKE_CROSSCOMPILING_EMULATOR} "$<TARGET_FILE:HanviBench>" --rounds 1 ${_training_args}
            COMMAND "${LLVM_PROFDATA_EXECUTABLE}" merge -o "${CMAKE_BINARY_DIR}/hanvi.profdata" "${_raw_profile}"
            DEPENDS HanviBench
            WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
            COMMENT "Training the PGO profile on ${HANVI_PGO_TRAINING}"
            VERBATIM)
endif ()
