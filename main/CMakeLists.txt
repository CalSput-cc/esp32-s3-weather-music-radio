idf_component_register(SRCS "main.cpp" "lcd_picture.cpp" "weather.cpp" "weather_view.cpp" "sht30.cpp" "tea5767.cpp" "rgb_led.cpp" "audio.cpp"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_driver_rmt esp_adc esp_driver_spi esp_lcd esp_wifi
                                     esp_event esp_netif esp_http_client mbedtls json nvs_flash
                       EMBED_FILES "chinese_font.bin")

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/display_image.rgb565")
    target_add_binary_data(${COMPONENT_LIB} "display_image.rgb565" BINARY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DASHBOARD_WALLPAPER)
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/demo_music.pcm")
    target_add_binary_data(${COMPONENT_LIB} "demo_music.pcm" BINARY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DASHBOARD_MUSIC)
endif()
