idf_component_register(
    SRCS "main.cpp" "ui.cpp" "api_model.cpp" "fake_api.cpp"
    INCLUDE_DIRS "." "../../../common"
    REQUIRES json esp_timer)
