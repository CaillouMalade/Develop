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
