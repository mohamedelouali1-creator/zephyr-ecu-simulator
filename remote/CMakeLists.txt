cmake_minimum_required(VERSION 3.20.0)
# ECU Simulator — appcpu: PLANT (OpenAMP remote)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ecu_simulator_remote)

message(STATUS "${BOARD} compiles as PLANT remote in the ECU simulator")

target_sources(app PRIVATE
    src/main.c
    src/plant_engine.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/engine_plant.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine/fault_injection.c
)

target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/engine
)
