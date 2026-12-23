# hw-newsheen-puck board HAL — an ordinary spangap component (not a buildable).
#
# Compiles the Retia Newsheen puck board code: the LoRa CS park, the lamp LEDs
# and the button that works them (newsheenpuck.cpp). No on-device UI.
#
# app_main is NOT here — it's generated into the reticulous/reticulous buildable
# that adds this board with `--with`. This component just exports the board
# hooks the generated dispatcher calls.
include(${CMAKE_CURRENT_LIST_DIR}/spangap_requires.cmake)
idf_component_register(
    SRCS
        "src/newsheenpuck.cpp"
        # This board's one self-assertion (detect_hw), called by
        # spangapConfirmBoard() from serviceRunStart(), before the first onStart().
        "src/detect.cpp"
        ${SPANGAP_CONDITIONAL_SRCS}
    INCLUDE_DIRS "include" ${SPANGAP_CONDITIONAL_INCLUDE_DIRS}
    REQUIRES
        ${SPANGAP_REQUIRES}
        driver
        esp_driver_rmt
        esp_event
        esp_timer
        hal
        soc
        esp_netif
        esp_wifi
        lwip
)
