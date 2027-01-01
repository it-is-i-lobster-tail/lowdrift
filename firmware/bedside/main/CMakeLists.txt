if(CONFIG_LOWDRIFT_SIM)
    set(hal "hal_sim.c" "bench.c")
    set(embed EMBED_FILES "../sim/rain.aac")
else()
    set(hal "hal_board.c" "ble.c")
endif()
idf_component_register(SRCS "main.c" "store.c" "console.c" "audio.c" "card.c" "app_link.c" ${hal} INCLUDE_DIRS "." ${embed}
    REQUIRES core sound link bt esp_driver_uart fatfs wear_levelling sdmmc esp_driver_sdmmc nvs_flash esp_driver_gpio esp_driver_ledc esp_driver_i2c esp_driver_i2s esp_adc esp_timer app_update)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
