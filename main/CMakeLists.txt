# 基础依赖。WiFi/Web 组件无条件引入：代码是否参与编译由 af_wifi.c/h 里的
# CONFIG_AF_WIFI_ENABLE 宏控制，未引用的组件链接时会被丢弃，不增加固件体积。
# （不能用 if(CONFIG_AF_WIFI_ENABLE) 条件引入：首次构建时 CMake 先于 Kconfig
#   生成 sdkconfig 求值，新符号尚未定义会误判为关闭，导致头文件找不到）
set(PRIV_REQ
    af_display
    ascii_ocean
    xmas_scene
    bubu_scene
    nvs_flash
    esp_system
    esp_timer
    esp_driver_usb_serial_jtag
    esp_wifi
    esp_netif
    esp_event
    esp_http_server
    mdns
    bt
    freertos
    log
)

idf_component_register(
    SRCS
        "main.cpp"
        "af_ble.c"
        "af_ble_cmd.c"
        "af_tank.cpp"
        "af_tank_store.c"
        "af_wifi.c"
        "af_portal.c"
    INCLUDE_DIRS
        "."
    PRIV_REQUIRES
        ${PRIV_REQ}
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-O2>
    $<$<COMPILE_LANGUAGE:CXX>:-Wall>
    $<$<COMPILE_LANGUAGE:CXX>:-Wextra>
    $<$<COMPILE_LANGUAGE:CXX>:-Werror>
    $<$<COMPILE_LANGUAGE:CXX>:-Wshadow>
    $<$<COMPILE_LANGUAGE:CXX>:-Wdouble-promotion>
    $<$<COMPILE_LANGUAGE:CXX>:-Wfloat-conversion>
)
