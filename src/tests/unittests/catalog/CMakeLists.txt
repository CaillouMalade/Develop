# Catalog API tests: darktable started without GUI on an in-memory library,
# as darktable-cli does, with a few integration test images imported. They
# call the src/common/ catalog functions directly, in milliseconds.
set(DT_TEST_IMAGES "${CMAKE_SOURCE_DIR}/src/tests/integration/images")

if(EXISTS "${DT_TEST_IMAGES}/mire1.cr2")
  foreach(suite test_catalog_basics test_catalog_film test_catalog_metadata test_catalog_presets test_catalog_styles test_catalog_tags test_catalog_filter)
    add_cmocka_test(${suite}
                    SOURCES ${suite}.c catalog_fixture.c
                    LINK_LIBRARIES lib_darktable cmocka)
    target_compile_definitions(${suite} PRIVATE
      DT_TEST_DATADIR="${CMAKE_BINARY_DIR}/share/darktable"
      DT_TEST_MODULEDIR="${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/darktable"
      DT_TEST_IMAGES="${DT_TEST_IMAGES}")
    if(WIN32)
      _copy_required_library(${suite} lib_darktable)
    endif(WIN32)
  endforeach()
else()
  message(WARNING "catalog tests disabled: integration test images missing (git submodule)")
endif()

# generates its pictures, so it runs without the integration test images
add_cmocka_test(test_file_safety
                SOURCES test_file_safety.c
                LINK_LIBRARIES lib_darktable cmocka)
target_compile_definitions(test_file_safety PRIVATE
  DT_TEST_DATADIR="${CMAKE_BINARY_DIR}/share/darktable"
  DT_TEST_MODULEDIR="${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/darktable")
if(WIN32)
  _copy_required_library(test_file_safety lib_darktable)
endif(WIN32)

# with a library file and, in a second process, :memory:
add_cmocka_test(test_private_masks
                SOURCES test_private_masks.c
                LINK_LIBRARIES lib_darktable cmocka)
target_compile_definitions(test_private_masks PRIVATE
  DT_TEST_DATADIR="${CMAKE_BINARY_DIR}/share/darktable"
  DT_TEST_MODULEDIR="${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/darktable")
if(WIN32)
  _copy_required_library(test_private_masks lib_darktable)
endif(WIN32)

# also starts itself again, to be killed while it writes
add_cmocka_test(test_enhance
                SOURCES test_enhance.c
                LINK_LIBRARIES lib_darktable cmocka)
target_compile_definitions(test_enhance PRIVATE
  DT_TEST_DATADIR="${CMAKE_BINARY_DIR}/share/darktable"
  DT_TEST_MODULEDIR="${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}/darktable"
  DT_TEST_MODELS="${CMAKE_CURRENT_SOURCE_DIR}/../ai/rawdenoise")
if(USE_AI)
  file(COPY ../ai/rawdenoise/test-rawdenoise ../ai/semantic/test-semantic
       DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/mask-models")
  add_test(NAME test_enhance_masks COMMAND test_enhance --masks "${CMAKE_CURRENT_BINARY_DIR}/mask-models")
  set_tests_properties(test_enhance_masks PROPERTIES TIMEOUT 180)
endif()
if(WIN32)
  _copy_required_library(test_enhance lib_darktable)
  # as in ../ai: System32 has an older runtime of the same name
  if(USE_AI AND NOT ONNXRuntime_SYSTEM_PACKAGE)
    add_library(test_enhance_ort MODULE enhance_ort.c)
    target_include_directories(test_enhance_ort SYSTEM PRIVATE ${ONNXRuntime_INCLUDE_DIRS})
    target_link_libraries(test_enhance_ort PRIVATE ${GModule_LIBRARIES} ${Glib_LIBRARIES})
    target_compile_definitions(test_enhance_ort PRIVATE DT_TEST_RUNTIME="$<TARGET_FILE:onnxruntime::onnxruntime>")
    add_dependencies(test_enhance test_enhance_ort)
    add_test(NAME test_enhance_fallback COMMAND test_enhance --fallback "$<TARGET_FILE:test_enhance_ort>")

    file(GLOB _ORT_TEST_DLLS "${ONNXRuntime_LIB_DIR}/onnxruntime*.dll")
    foreach(_ort_dll ${_ORT_TEST_DLLS})
      add_custom_command(TARGET test_enhance POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_ort_dll}" "$<TARGET_FILE_DIR:test_enhance>")
    endforeach()
  endif()
endif(WIN32)
