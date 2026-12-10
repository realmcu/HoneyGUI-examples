#
# Copyright (c) 2026, Realtek Semiconductor Corporation
#
# SPDX-License-Identifier: MIT
#

cmake_minimum_required(VERSION 3.10)

if(CONFIG_REALTEK_BUILD_AUDIO_VISUALIZER_DEMO)
    target_sources(${GUI_TARGET_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/example_audio_visualizer.c
        ${CMAKE_CURRENT_SOURCE_DIR}/audio_vis_demo.c
        ${CMAKE_CURRENT_SOURCE_DIR}/audio_vis.c
        ${CMAKE_CURRENT_SOURCE_DIR}/audio_vis_clip.c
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
endif()
