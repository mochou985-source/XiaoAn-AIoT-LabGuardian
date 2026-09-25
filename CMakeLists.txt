# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

# Windows limits process command lines; the P4 + ESP-WHO include list can exceed
# that limit when the checkout is nested under a long desktop/workspace path.
if(CMAKE_HOST_WIN32)
    set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON CACHE BOOL "Use compiler response files" FORCE)
endif()

set(CCACHE_ENABLE 0 CACHE BOOL "Disable ccache in this workspace" FORCE)

set(EXTRA_COMPONENT_DIRS
    components/esp-who/components/who_task
    components/esp-who/components/who_frame_cap
    components/esp-who/components/who_detect
    components/esp-who/components/who_recognition
    components/esp-who/components/who_peripherals/who_cam
    components/esp-who/components/who_peripherals/who_usb
)

# Optional offline builds may reuse an already downloaded, matching component
# cache. Normal builds use the pinned main/idf_component.yml and IDF manager.
set(LABGUARDIAN_CACHED_COMPONENTS "" CACHE PATH "Existing managed component cache")
if(LABGUARDIAN_CACHED_COMPONENTS)
    list(APPEND EXTRA_COMPONENT_DIRS "${LABGUARDIAN_CACHED_COMPONENTS}")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(labguardian_p4)

# ESP-IDF selects the SRAM layout for the configured P4 revision.
# Never rewrite generated sections.ld here: the old rev1 split mapped data
# to an undefined sram_low region on rev3, producing a boot-crashing image.
# Treat linker warnings (including undefined memory regions) as build errors.
idf_build_get_property(labguardian_elf EXECUTABLE)
target_link_options(${labguardian_elf} PRIVATE "-Wl,--fatal-warnings")
