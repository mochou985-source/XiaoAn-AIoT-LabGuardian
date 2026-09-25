idf_component_register(
    INCLUDE_DIRS "include"
)

# Force-include wifi_remote_defaults.h globally so CONFIG_WIFI_RMT_* macros
# are always defined, even when esp_wifi_remote's Kconfig is not merged.
idf_build_set_property(COMPILE_OPTIONS
    "-include${CMAKE_CURRENT_LIST_DIR}/include/wifi_remote_defaults.h" APPEND)
