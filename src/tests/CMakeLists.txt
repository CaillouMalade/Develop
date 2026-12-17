include_directories("${CMAKE_CURRENT_BINARY_DIR}/../")

add_executable(darktable-test-variables variables.c)
target_link_libraries(darktable-test-variables lib_darktable)

if(WIN32)
    # This tester sets up a darktable instance (of sorts). Hence it expects libraries at ../lib/darktable
    # Easiest way to comply with this on Windows: Put tester executable in same directory as darktable executable
    set_target_properties(darktable-test-variables PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${DARKTABLE_BINDIR}
    )
endif(WIN32)

add_executable(develop-test-workflow develop_workflow.c)
target_link_libraries(develop-test-workflow lib_darktable)
set_target_properties(develop-test-workflow PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${DARKTABLE_BINDIR})

add_executable(develop-test-studio develop_studio.c develop_processing.c)
target_link_libraries(develop-test-studio lib_darktable)
set_target_properties(develop-test-studio PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${DARKTABLE_BINDIR})

add_subdirectory(unittests)
