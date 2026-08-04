# SPDX-License-Identifier: Apache-2.0

# Add the external project (the PLANT on the appcpu)
ExternalZephyrProject_Add(
    APPLICATION ecu_simulator_remote
    SOURCE_DIR ${APP_DIR}/remote
    BOARD ${SB_CONFIG_OPENAMP_REMOTE_BOARD}
  )

# Build the remote first: the primary image embeds the remote image
# (esp_appcpu_image_load / CONFIG_SOC_ENABLE_APPCPU)
add_dependencies(${DEFAULT_IMAGE} ecu_simulator_remote)
sysbuild_add_dependencies(CONFIGURE ${DEFAULT_IMAGE} ecu_simulator_remote)
