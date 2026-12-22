add_cmocka_test(test_hdr_transfer
                SOURCES test-hdr-transfer.c
                LINK_LIBRARIES lib_darktable cmocka)

if(WIN32)
    _copy_required_library(test_hdr_transfer lib_darktable)
endif(WIN32)
