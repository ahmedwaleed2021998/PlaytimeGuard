/* Playtime Guard for PS4 - Safe dynamic SPRX loading and relocation page isolation.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PGUARD_PS4_MODULES_H
#define PGUARD_PS4_MODULES_H

#include <stddef.h>
#include <stdint.h>

int ps4_module_private_pages(uintptr_t begin, uintptr_t end, size_t page_size);
int ps4_modules_initialize(void);
uint32_t ps4_module_load(const char *name);
void *ps4_module_symbol(uint32_t handle, const char *name);

#endif
