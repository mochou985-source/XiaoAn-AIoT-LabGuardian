/* wifi_remote_defaults.h — Fallback defines for CONFIG_WIFI_RMT_* macros
 * These are needed when esp_wifi_remote's Kconfig definitions are not
 * merged into sdkconfig by the IDF component manager.
 * This header is force-included via compiler flags. */
#pragma once

/* This file is force-included before normal source headers. Load the real
 * configuration first: fallbacks must never predefine a conflicting value. */
#include "sdkconfig.h"

#ifndef CONFIG_WIFI_RMT_STATIC_RX_BUFFER_NUM
#define CONFIG_WIFI_RMT_STATIC_RX_BUFFER_NUM  16
#endif
#ifndef CONFIG_WIFI_RMT_DYNAMIC_RX_BUFFER_NUM
#define CONFIG_WIFI_RMT_DYNAMIC_RX_BUFFER_NUM  64
#endif
#ifndef CONFIG_WIFI_RMT_TX_BUFFER_TYPE
#define CONFIG_WIFI_RMT_TX_BUFFER_TYPE  1
#endif
/* Static and dynamic TX are mutually exclusive Kconfig choices. */
#if CONFIG_WIFI_RMT_TX_BUFFER_TYPE == 1
#ifndef CONFIG_WIFI_RMT_DYNAMIC_TX_BUFFER
#define CONFIG_WIFI_RMT_DYNAMIC_TX_BUFFER  1
#endif
#ifndef CONFIG_WIFI_RMT_DYNAMIC_TX_BUFFER_NUM
#define CONFIG_WIFI_RMT_DYNAMIC_TX_BUFFER_NUM  64
#endif
#endif
#ifndef CONFIG_WIFI_RMT_STATIC_RX_MGMT_BUFFER
#define CONFIG_WIFI_RMT_STATIC_RX_MGMT_BUFFER  1
#endif
#ifndef CONFIG_WIFI_RMT_DYNAMIC_RX_MGMT_BUF
#define CONFIG_WIFI_RMT_DYNAMIC_RX_MGMT_BUF  0
#endif
#ifndef CONFIG_WIFI_RMT_RX_MGMT_BUF_NUM_DEF
#define CONFIG_WIFI_RMT_RX_MGMT_BUF_NUM_DEF  5
#endif
#ifndef CONFIG_WIFI_RMT_AMPDU_TX_ENABLED
#define CONFIG_WIFI_RMT_AMPDU_TX_ENABLED  1
#endif
#ifndef CONFIG_WIFI_RMT_TX_BA_WIN
#define CONFIG_WIFI_RMT_TX_BA_WIN  32
#endif
#ifndef CONFIG_WIFI_RMT_AMPDU_RX_ENABLED
#define CONFIG_WIFI_RMT_AMPDU_RX_ENABLED  1
#endif
#ifndef CONFIG_WIFI_RMT_RX_BA_WIN
#define CONFIG_WIFI_RMT_RX_BA_WIN  32
#endif
#ifndef CONFIG_WIFI_RMT_NVS_ENABLED
#define CONFIG_WIFI_RMT_NVS_ENABLED  1
#endif
#ifndef CONFIG_WIFI_RMT_SOFTAP_BEACON_MAX_LEN
#define CONFIG_WIFI_RMT_SOFTAP_BEACON_MAX_LEN  752
#endif
#ifndef CONFIG_WIFI_RMT_MGMT_SBUF_NUM
#define CONFIG_WIFI_RMT_MGMT_SBUF_NUM  32
#endif
#ifndef CONFIG_WIFI_RMT_IRAM_OPT
#define CONFIG_WIFI_RMT_IRAM_OPT  1
#endif
#ifndef CONFIG_WIFI_RMT_ENABLE_WPA3_SAE
#define CONFIG_WIFI_RMT_ENABLE_WPA3_SAE  1
#endif
#ifndef CONFIG_WIFI_RMT_ESPNOW_MAX_ENCRYPT_NUM
#define CONFIG_WIFI_RMT_ESPNOW_MAX_ENCRYPT_NUM  7
#endif
#ifndef CONFIG_WIFI_RMT_MBEDTLS_CRYPTO
#define CONFIG_WIFI_RMT_MBEDTLS_CRYPTO  1
#endif
#ifndef CONFIG_WIFI_RMT_MBEDTLS_TLS_CLIENT
#define CONFIG_WIFI_RMT_MBEDTLS_TLS_CLIENT  1
#endif
#ifndef CONFIG_WIFI_RMT_TX_HETB_QUEUE_NUM
#define CONFIG_WIFI_RMT_TX_HETB_QUEUE_NUM  3
#endif
#ifndef CONFIG_WIFI_RMT_ENTERPRISE_SUPPORT
#define CONFIG_WIFI_RMT_ENTERPRISE_SUPPORT  1
#endif
#ifndef CONFIG_WIFI_RMT_GMAC_SUPPORT
#define CONFIG_WIFI_RMT_GMAC_SUPPORT  1
#endif
#ifndef CONFIG_WIFI_RMT_SOFTAP_SUPPORT
#define CONFIG_WIFI_RMT_SOFTAP_SUPPORT  1
#endif
