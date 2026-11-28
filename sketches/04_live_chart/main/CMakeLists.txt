idf_component_register(
    SRCS "main.cpp" "ui.cpp" "net.cpp"
    INCLUDE_DIRS "." "../../../common"
    REQUIRES temp_api esp_wifi esp_netif esp_event nvs_flash esp_http_client lwip esp_timer)
