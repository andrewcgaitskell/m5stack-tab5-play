idf_component_register(
    SRCS "main.cpp" "ui.cpp" "fake_api.cpp"
    INCLUDE_DIRS "." "../../../common"
    REQUIRES json esp_timer temp_api)
