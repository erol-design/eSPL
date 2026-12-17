# SPDX-License-Identifier: MIT
# Peripheral examples (ST SPL layout: <MODULE>/<MODULE>_<Scenario>/main.c), CMake + Arm GCC:
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=../../cmake/arm-none-eabi-gcc.cmake
#   cmake --build build                         # every example
#   cmake --build build --target ADC_DmaScan    # one example
# Output: build/<example>.elf, .hex and .bin. Every example folder holding a main.c becomes one
# image; the target name is the folder name. Shared board helpers: Common/ex_board.c.
# Default device and linker script: STM32G431RBTx (NUCLEO-G431RB); another SKU:
# -DESPL_G4_DEVICE=... and -DEX_LINKER_SCRIPT=.... An example whose peripheral the SKU lacks
# (HRTIM, FMC, QUADSPI, ...) still builds; it prints that it needs another SKU and stops.
cmake_minimum_required(VERSION 3.15)
project(G4_Peripheral_Examples LANGUAGES C ASM)

set(ESPL_G4_DEVICE STM32G431xx CACHE STRING "CMSIS device macro")
set(EX_LINKER_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/../G431_Template/STM32G431xB_FLASH.ld" CACHE FILEPATH
    "GNU ld script")
set(EX_BOARD_DIR "${CMAKE_CURRENT_LIST_DIR}/Common")

add_subdirectory(../.. espl_g4)

add_library(ex_board OBJECT ${EX_BOARD_DIR}/ex_board.c)
target_include_directories(ex_board PUBLIC ${EX_BOARD_DIR})
target_link_libraries(ex_board PUBLIC espl::g4)
target_compile_options(ex_board PRIVATE -Wall -Wextra -Wconversion -Werror)
set_target_properties(ex_board PROPERTIES C_EXTENSIONS OFF)

file(GLOB EX_MAINS CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_LIST_DIR}
    ${CMAKE_CURRENT_LIST_DIR}/*/*/main.c)
list(SORT EX_MAINS)

find_program(ESPL_OBJCOPY NAMES arm-none-eabi-objcopy)
foreach(m IN LISTS EX_MAINS)
    get_filename_component(dir ${m} DIRECTORY)
    get_filename_component(t ${dir} NAME)
    file(GLOB extra_src ${CMAKE_CURRENT_LIST_DIR}/${dir}/*.c)
    add_executable(${t} ${extra_src} $<TARGET_OBJECTS:ex_board>)
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/${dir} ${EX_BOARD_DIR})
    set_target_properties(${t} PROPERTIES SUFFIX ".elf" C_EXTENSIONS OFF)
    target_compile_options(${t} PRIVATE -Wall -Wextra -Wconversion -Werror)
    target_link_libraries(${t} PRIVATE espl::g4 espl::g4_startup m)
    target_link_options(${t} PRIVATE "-T${EX_LINKER_SCRIPT}"
        "-Wl,-Map=$<TARGET_FILE_DIR:${t}>/${t}.map")
    set_property(TARGET ${t} APPEND PROPERTY LINK_DEPENDS "${EX_LINKER_SCRIPT}")
    if(ESPL_OBJCOPY)
        add_custom_command(TARGET ${t} POST_BUILD
            COMMAND ${ESPL_OBJCOPY} -O ihex $<TARGET_FILE:${t}> $<TARGET_FILE_DIR:${t}>/${t}.hex
            COMMAND ${ESPL_OBJCOPY} -O binary $<TARGET_FILE:${t}> $<TARGET_FILE_DIR:${t}>/${t}.bin
            VERBATIM)
    endif()
endforeach()
