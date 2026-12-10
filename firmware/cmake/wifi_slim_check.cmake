# configure-time gate for the cloud-brain station build (sdkconfig.supermini-wifi):
# the lean Wi-Fi buffer set is the RAM gate for BLE + Wi-Fi on the one radio.
# Runs only when CONFIG_POCKET_TANK_BRAIN_AUTOJOIN=y (pt_wifi_slim_check_if_cloud_brain);
# the shipping no-radio stub build never reaches here.
function(pt_wifi_slim_check)
    set(pt_bad "")

    if(NOT "${CONFIG_POCKET_TANK_WIFI}" STREQUAL "y")
        list(APPEND pt_bad "CONFIG_POCKET_TANK_WIFI=${CONFIG_POCKET_TANK_WIFI} (want y)")
    endif()

    # RX / management / BA window: the slim set the RAM budget was measured on.
    set(pt_keys
        CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM
        CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM
        CONFIG_ESP_WIFI_MGMT_SBUF_NUM
        CONFIG_ESP_WIFI_RX_BA_WIN)
    set(pt_wants 2 4 16 4)

    while(pt_wants)
        list(POP_FRONT pt_wants pt_want)
        list(POP_FRONT pt_keys pt_key)
        if(NOT "${${pt_key}}" STREQUAL "${pt_want}")
            list(APPEND pt_bad "${pt_key}=${${pt_key}} (want ${pt_want})")
        endif()
    endwhile()

    # TX: pin the buffer type that is actually active. Kconfig drops the dormant
    # counterpart's number from sdkconfig, so that side is not checked; the active
    # type's number must match the measured slim value.
    if("${CONFIG_ESP_WIFI_STATIC_TX_BUFFER}" STREQUAL "y")
        if(NOT "${CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM}" STREQUAL "8")
            list(APPEND pt_bad "CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=${CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM} (want 8)")
        endif()
    elseif("${CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER}" STREQUAL "y")
        if(NOT "${CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM}" STREQUAL "4")
            list(APPEND pt_bad "CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=${CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM} (want 4)")
        endif()
    else()
        list(APPEND pt_bad "CONFIG_ESP_WIFI_STATIC_TX_BUFFER=y or CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER=y (want one TX buffer type)")
    endif()

    if(pt_bad)
        string(REPLACE ";" "\n  " pt_bad "${pt_bad}")
        message(FATAL_ERROR "pocket-tank: the cloud-brain station build (sdkconfig.supermini-wifi) is misconfigured - the Wi-Fi slim buffer set is the RAM gate:\n  ${pt_bad}\nFix sdkconfig.supermini-wifi (or delete firmware/sdkconfig so the overlay is re-applied), then configure again.")
    endif()

    message(STATUS "pocket-tank: cloud-brain station build - Wi-Fi slim buffer set verified")
endfunction()

# Guarded entry point: the check fires only for the cloud-brain station build;
# the shipping no-radio stub build (marker off) skips it entirely.
function(pt_wifi_slim_check_if_cloud_brain)
    if("${CONFIG_POCKET_TANK_BRAIN_AUTOJOIN}" STREQUAL "y")
        pt_wifi_slim_check()
    endif()
endfunction()
