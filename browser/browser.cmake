# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# The T-Display P4's build (../CMakeLists.txt): the browser's engine is made by its own Makefile with the compiler that the
# firmware is made with, and goes with it into the flash, in the partition "web". Without make (on Windows) it is left out:
# the firmware is the same, and says that the browser's part isn't there
find_program(tropo_make NAMES make gmake)
if(tropo_make)
    include(ProcessorCount)
    ProcessorCount(tropo_jobs)
    idf_build_get_property(tropo_python PYTHON)
    set(tropo_web ${CMAKE_BINARY_DIR}/browser/web.bin)
    # (make knows what is to be made again)
    add_custom_target(browser ALL
        COMMAND ${tropo_make} --no-print-directory -s -j${tropo_jobs} -C ${CMAKE_CURRENT_LIST_DIR} T=p4 O=${CMAKE_BINARY_DIR}/browser PY=${tropo_python} ${tropo_web}
        BYPRODUCTS ${tropo_web}
        COMMENT "The web browser's engine"
        VERBATIM)
    esptool_py_flash_to_partition(flash web ${tropo_web})
    add_dependencies(flash browser)
else()
    message(WARNING "There is no make here: the web browser's engine isn't built (browser/README.md)")
endif()
