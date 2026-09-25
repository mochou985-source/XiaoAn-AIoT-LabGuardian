set(CAM_WEB_RICH_ASSETS
    "web_assets/index.html"
    "web_assets/app.js.gz"
    "web_assets/app.css.gz"
)

set(CAM_WEB_HAS_RICH_ASSETS 1)
foreach(asset IN LISTS CAM_WEB_RICH_ASSETS)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${asset}")
        set(CAM_WEB_HAS_RICH_ASSETS 0)
    endif()
endforeach()

if(CAM_WEB_HAS_RICH_ASSETS)
    set(CAM_WEB_BINARY_ASSETS
        "web_assets/app.js.gz"
        "web_assets/app.css.gz"
    )
    idf_component_register(
        SRCS "cam_web.c" "cam_notice.c"
        INCLUDE_DIRS "include"
        REQUIRES esp_http_server llm_client project_config vision_review esp_timer esp_hw_support json
        # ESP-IDF derives linker symbols from the basename (for example
        # _binary_index_html_start), not the relative directory.  Embed only
        # this index file in the rich build so the fallback index cannot
        # collide with it at link time.
        EMBED_TXTFILES "web_assets/index.html"
        EMBED_FILES ${CAM_WEB_BINARY_ASSETS}
    )
else()
    message(WARNING "cam_web rich Web assets missing; serving lightweight index.html fallback")
    idf_component_register(
        SRCS "cam_web.c" "cam_notice.c"
        INCLUDE_DIRS "include"
        REQUIRES esp_http_server llm_client project_config vision_review esp_timer esp_hw_support json
        EMBED_TXTFILES "index.html"
    )
endif()

target_compile_definitions(${COMPONENT_LIB} PRIVATE CAM_WEB_HAS_RICH_ASSETS=${CAM_WEB_HAS_RICH_ASSETS})
