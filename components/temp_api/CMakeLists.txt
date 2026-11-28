# Parser + data model for the home server's temperature API (GitHub issue #1).
# Shared by every sketch that shows temperatures; no LVGL or networking here.
idf_component_register(
    SRCS "api_model.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES json)
