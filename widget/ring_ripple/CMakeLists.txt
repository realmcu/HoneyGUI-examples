#
# Copyright (c) 2026, Realtek Semiconductor Corporation
#
# SPDX-License-Identifier: MIT
#

cmake_minimum_required(VERSION 3.10)

if(CONFIG_REALTEK_BUILD_RING_RIPPLE_DEMO)
    target_sources(${GUI_TARGET_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/example_ring_ripple.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ring_ripple_demo.c
        ${CMAKE_CURRENT_SOURCE_DIR}/ring_ripple.c
    )
    target_include_directories(${GUI_TARGET_NAME} PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_compile_definitions(${GUI_TARGET_NAME} PRIVATE
        DRV_LCD_WIDTH=466
        DRV_LCD_HEIGHT=466
        DRV_PIXEL_BITS=16
        DRV_LCD_CORNER_RADIUS=-1
    )
    # board A/B: RING_RIPPLE_PREDECODE=1 decodes frames into RAM, 0 (default on
    # target) lets the PPE path IDU-decode per section
    if(DEFINED ENV{RING_RIPPLE_PREDECODE})
        target_compile_definitions(${GUI_TARGET_NAME} PRIVATE
            RING_RIPPLE_PREDECODE=$ENV{RING_RIPPLE_PREDECODE})
    endif()
endif()
