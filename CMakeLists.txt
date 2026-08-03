cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ecu_simulator)

target_sources(app PRIVATE 
    src/main.c
    src/state/state_vector.c
    src/engine/engine_plant.c
    src/engine/engine_ecu.c
    src/engine/fault_injection.c
    src/diag/dem.c
    src/diag/nvm.c
    src/diag/ffm.c
    src/comm/doip_server.c
    src/comm/uds_core.c
    src/comm/control_server.c
    src/led/led_rgb.c
)

target_include_directories(app PRIVATE 
    src/state
    src/engine
    src/diag
    src/comm
    src/led
)
