idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "." "../../../common"
    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_client json lwip esp_timer)
