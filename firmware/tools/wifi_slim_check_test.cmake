# Run: cmake -P firmware/tools/wifi_slim_check_test.cmake
set(here "${CMAKE_CURRENT_LIST_DIR}")
set(check "${here}/../cmake/wifi_slim_check.cmake")
set(case "${here}/wifi_slim_check_case.cmake")
set(good "CONFIG_POCKET_TANK_WIFI=y;CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM=2;CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM=4;CONFIG_ESP_WIFI_STATIC_TX_BUFFER=y;CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=8;CONFIG_ESP_WIFI_MGMT_SBUF_NUM=16;CONFIG_ESP_WIFI_RX_BA_WIN=4")
set(fail 0)

function(expect name cfg want_rc want_text)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DCHECK_FILE=${check}" "-DCASE_CFG=${cfg}" -P "${case}"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    set(all "${out}${err}")
    if(NOT rc EQUAL want_rc)
        message(SEND_ERROR "${name}: rc=${rc}, want ${want_rc}\n${all}")
        return()
    endif()
    if(want_text AND NOT all MATCHES "${want_text}")
        message(SEND_ERROR "${name}: output lacks ${want_text}\n${all}")
    endif()
    message(STATUS "${name}: ok")
endfunction()

expect(good-good "${good}" 0 "slim buffer set verified")

string(REPLACE "CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=8" "CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=4" static4 "${good}")
expect(static-tx-4 "${static4}" 1 "CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=4 \\(want 8\\)")

set(dyn "${good}")
string(REPLACE "CONFIG_ESP_WIFI_STATIC_TX_BUFFER=y" "CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER=y" dyn "${dyn}")
string(REPLACE "CONFIG_ESP_WIFI_STATIC_TX_BUFFER_NUM=8" "CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=4" dyn "${dyn}")
expect(dynamic-tx-good "${dyn}" 0 "slim buffer set verified")

string(REPLACE "CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=4" "CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=8" dyn8 "${dyn}")
expect(dynamic-tx-8 "${dyn8}" 1 "CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER_NUM=8 \\(want 4\\)")

string(REPLACE "CONFIG_POCKET_TANK_WIFI=y" "CONFIG_POCKET_TANK_WIFI=" off "${good}")
expect(wifi-off "${off}" 1 "CONFIG_POCKET_TANK_WIFI")

string(REPLACE "CONFIG_ESP_WIFI_MGMT_SBUF_NUM=16" "CONFIG_ESP_WIFI_MGMT_SBUF_NUM=32" mgmt "${good}")
expect(mgmt-32 "${mgmt}" 1 "CONFIG_ESP_WIFI_MGMT_SBUF_NUM=32 \\(want 16\\)")

string(REPLACE ";CONFIG_ESP_WIFI_RX_BA_WIN=4" "" norxba "${good}")
expect(no-rxba "${norxba}" 1 "CONFIG_ESP_WIFI_RX_BA_WIN")

message(STATUS "wifi-slim-check-test: ok")
