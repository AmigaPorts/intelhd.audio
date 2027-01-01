# SPDX-License-Identifier: MPL-2.0
cmake_minimum_required(VERSION 3.14.0)
project(intelhd.audio LANGUAGES C VERSION 4.2)

set(CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

include(CPM-init)

get_verstring(VERSTRING)

if(NOT TARGET pcie)
    CPMGetPackage(pcie.library)
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${PROJECT_SOURCE_DIR}/install" CACHE PATH "Install path" FORCE)
endif()

add_executable(intelhd.audio
    src/main.c
    src/exclusion.c
    src/playback.c
    src/hda_controller.c
    src/master.c
    src/hda_codec.c
)

target_include_directories(intelhd.audio PRIVATE include/internal)
target_compile_definitions(intelhd.audio PRIVATE
    VERSION_STRING="${VERSTRING}"
    LIBRARY_VERSION=${PROJECT_VERSION_MAJOR}
    LIBRARY_REVISION=${PROJECT_VERSION_MINOR}
    LIBRARY_NAME="${PROJECT_NAME}"
)
target_compile_options(intelhd.audio PRIVATE -m68020 -Os -ffreestanding -fomit-frame-pointer
    -fno-builtin -fno-common -Wall -Wextra -Werror)
set_source_files_properties(src/exclusion.c PROPERTIES COMPILE_OPTIONS
    "-fcall-saved-d0;-fcall-saved-d1;-fcall-saved-a0;-fcall-saved-a1")
target_link_options(intelhd.audio PRIVATE -m68020 -nostdlib -nostartfiles -s
    "-Wl,-T${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds"
    "-Wl,-Map,${CMAKE_CURRENT_BINARY_DIR}/intelhd.audio.map")
set_property(TARGET intelhd.audio APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ldscript.lds")
target_link_libraries(intelhd.audio PRIVATE pcie gcc)

check_rom(intelhd.audio intelhd.audio)

add_library(intelhd_mode OBJECT audio_modes/mode.c)
target_compile_options(intelhd_mode PRIVATE -m68020 -ffreestanding -Wall -Wextra -Werror)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/INTELHD"
    COMMAND "${CMAKE_OBJCOPY}" -O binary --only-section=.data $<TARGET_OBJECTS:intelhd_mode>
        "${CMAKE_CURRENT_BINARY_DIR}/INTELHD"
    DEPENDS intelhd_mode $<TARGET_OBJECTS:intelhd_mode> VERBATIM)
add_custom_target(intelhd_modes ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/INTELHD")
add_dependencies(intelhd.audio intelhd_modes)

add_executable(IntelHdTone EXCLUDE_FROM_ALL tests/tone.c)
target_compile_options(IntelHdTone PRIVATE -m68020 -mcrt=clib2 -Os -Wall -Wextra -Werror)
target_link_options(IntelHdTone PRIVATE -m68020 -mcrt=clib2)

add_executable(IntelHdVolume src/volume.c src/master.c)
target_include_directories(IntelHdVolume PRIVATE include/internal)
target_compile_options(IntelHdVolume PRIVATE -m68020 -mcrt=nix20 -Os -Wall -Wextra -Werror)
target_link_options(IntelHdVolume PRIVATE -m68020 -mcrt=nix20)

add_executable(IntelHdMasterTest EXCLUDE_FROM_ALL tests/master_test.c)
target_include_directories(IntelHdMasterTest PRIVATE include/internal)
target_compile_options(IntelHdMasterTest PRIVATE -m68020 -mcrt=nix20 -Os -Wall -Wextra -Werror)
target_link_options(IntelHdMasterTest PRIVATE -m68020 -mcrt=nix20)

add_executable(IntelHdInfo EXCLUDE_FROM_ALL tests/controller_test.c src/hda_controller.c src/hda_codec.c src/master.c)
target_compile_definitions(IntelHdInfo PRIVATE INTELHD_DIAGNOSTIC)
target_include_directories(IntelHdInfo PRIVATE include/internal)
target_compile_options(IntelHdInfo PRIVATE -m68020 -mcrt=nix20 -Os -Wall -Wextra -Werror)
target_link_options(IntelHdInfo PRIVATE -m68020 -mcrt=nix20)
target_link_libraries(IntelHdInfo PRIVATE pcie)

add_project_info(
    "Intel High Definition Audio playback for AmigaOS 3.x"
    "marlon@amigadev.com (Marlon Beijer)"
    "driver/audio"
    "m68k-amigaos"
)
add_aminet_readme_generator(intelhd.audio "intelhd.audio.readme")

install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/intelhd.audio" DESTINATION Devs/AHI)
install(TARGETS IntelHdVolume RUNTIME DESTINATION Utilities)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/INTELHD" DESTINATION Devs/AudioModes)
install(FILES README.md SOURCES.md LICENSE DESTINATION Documentation/intelhd.audio)
