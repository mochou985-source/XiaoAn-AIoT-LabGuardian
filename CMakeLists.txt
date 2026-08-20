# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

set(CCACHE_ENABLE 0 CACHE BOOL "Disable ccache in this workspace" FORCE)

set(EXTRA_COMPONENT_DIRS
    components/esp-who/components/who_task
    components/esp-who/components/who_frame_cap
    components/esp-who/components/who_detect
    components/esp-who/components/who_recognition
    components/esp-who/components/who_peripherals/who_cam
    components/esp-who/components/who_peripherals/who_usb
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(labguardian_p4)

# Auto-patch sections.ld to split .dram0.data/.bss into sram_high
# (GCC 14.2 --enable-non-contiguous-regions broken on RISC-V)
set(LD_FILE "${CMAKE_BINARY_DIR}/esp-idf/esp_system/ld/sections.ld")
if(EXISTS "${LD_FILE}")
    file(READ "${LD_FILE}" _ld)

    # 1: trim .dram0.data, start .dram1.data in sram_high
    string(REPLACE
        "*(.jcr)\n    *(.data .data.*)\n    *(.dram1 .dram1.*)\n    _coredump_dram_start"
        "*(.jcr)\n    *(.data .data.*)\n    *(.dram1 .dram1.*)\n    _data_end_low = ABSOLUTE(.);\n  } > sram_low\n  .dram1.data :\n  {\n    _data_start_high = ABSOLUTE(.);\n    *(.data .data.*)\n    *(.dram1 .dram1.*)\n    _coredump_dram_start"
        _ld "${_ld}")

    # 2: close new .dram1.data → sram_high, rename old duplicate
    string(REPLACE
        "    *libtinyh264.a:h264bsd_vlc.*(.rodata .rodata.* .sdata2 .sdata2.* .srodata .srodata.*)\n    _data_end_low = ABSOLUTE(.);\n  } > sram_low\n  .dram1.data :\n  {\n    _data_start_high = ABSOLUTE(.);\n    *(.data .data.*)\n    *(.dram1 .dram1.*)\n    _coredump_dram_start"
        "    *libtinyh264.a:h264bsd_vlc.*(.rodata .rodata.* .sdata2 .sdata2.* .srodata .srodata.*)\n    _data_end_high = ABSOLUTE(.);\n  } > sram_high\n  .dram1_old :\n  {\n    _skip = ABSOLUTE(.);\n    *(.data .data.*)\n    *(.dram1 .dram1.*)\n    _coredump_dram_start"
        _ld "${_ld}")

    # 3: trim .dram0.bss
    string(REPLACE
        "     * (See components/esp_system/app.lf).\n\n     */\n    *(.bss .bss.*)\n    *(.dynbss .dynsbss .gnu.linkonce.b .gnu.linkonce.b.* .gnu.linkonce.sb .gnu.linkonce.sb.* .gnu.linkonce.sb2 .gnu.linkonce.sb2.* .sbss .sbss.* .sbss2 .sbss2.* .scommon .share.mem)\n    *(.ext_ram.bss .ext_ram.bss.*)\n    *(COMMON)\n    \n . = ALIGN(4); \n _bss_end_low = ABSOLUTE(.);\n  } > sram_low"
        "     * (See components/esp_system/app.lf).\n\n     */\n    /* bss -> .dram1.bss in sram_high */\n\n . = ALIGN(4);\n _bss_end_low = ABSOLUTE(.);\n  } > sram_low"
        _ld "${_ld}")

    file(WRITE "${LD_FILE}" "${_ld}")
    message(STATUS "sections.ld patched for P4 v1.x SRAM layout")
endif()
