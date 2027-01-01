add_library(hdmi-hstx INTERFACE)

target_sources(hdmi-hstx INTERFACE
        ${CMAKE_CURRENT_LIST_DIR}/hdmi-hstx.c
        ${CMAKE_CURRENT_LIST_DIR}/hstx_data_island.c
)

target_include_directories(hdmi-hstx INTERFACE ${CMAKE_CURRENT_LIST_DIR})

target_link_libraries(hdmi-hstx INTERFACE
        hardware_clocks
        hardware_dma
        hardware_irq
        hardware_resets
)
