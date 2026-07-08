#ifndef NVM_H
#define NVM_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

#include "dem.h"

void nvm_init(void);
void nvm_save_table(const dtc_entry_t *table, uint8_t count);
uint8_t nvm_load_table(dtc_entry_t *table, uint8_t max);
void nvm_save_ffm(const ff_snapshot_t *snapshots, uint8_t count);
uint8_t nvm_load_ffm(ff_snapshot_t *snapshots, uint8_t max);
void nvm_erase_all(void);

#endif
