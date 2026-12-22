cmake_minimum_required(VERSION 3.16)
project(solaros_messaging_volvelle NONE)
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
find_program(VOLVELLE_CC NAMES xtensa-esp32s3-elf-gcc)
if(NOT VOLVELLE_CC)
    message(FATAL_ERROR "xtensa-esp32s3-elf-gcc is required to build messaging-volvelle")
endif()
if(NOT SOLAROS_FIRMWARE_PROJECT_DIR)
    get_filename_component(SOLAROS_FIRMWARE_PROJECT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../solar_os" ABSOLUTE)
endif()
file(GLOB MESSAGING_VOLVELLE_INPUTS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../../src/*"
    "${CMAKE_CURRENT_SOURCE_DIR}/module.toml"
    "${SOLAROS_FIRMWARE_PROJECT_DIR}/include/solar_os*.h")
add_custom_command(OUTPUT messaging-volvelle.library.elf
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../../build.py"
        --package messaging-volvelle --firmware "${SOLAROS_FIRMWARE_PROJECT_DIR}" --cc "${VOLVELLE_CC}"
        --output "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS ${MESSAGING_VOLVELLE_INPUTS} "${CMAKE_CURRENT_SOURCE_DIR}/../../build.py"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/modules/espdl/layout.ld"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/modules/espdl/verify.py"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/scripts/native_component_check.c"
        "${SOLAROS_FIRMWARE_PROJECT_DIR}/src/services/solar_os_native_elf.c"
    VERBATIM)
add_custom_target(typed_elf ALL DEPENDS messaging-volvelle.library.elf)
