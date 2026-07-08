cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(ecu_core_test)

target_sources(app PRIVATE
    src/main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/state/state_vector.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/engine/engine_model.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/diag/dem.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/diag/nvm.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/diag/ffm.c
)

target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/state
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/diag
    ${CMAKE_CURRENT_SOURCE_DIR}/../../src/diag
)
