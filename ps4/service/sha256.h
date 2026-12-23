/* Playtime Guard for PS4 - Compact SHA-256 and salted PIN hashing.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PGUARD_SHA256_H
#define PGUARD_SHA256_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void guard_sha256(const void *data, size_t len, uint8_t digest[32]);
void guard_pin_hash(const char *salt, const char *pin, char out_hex[65]);
bool guard_constant_time_eq(const char *a, const char *b);
bool guard_valid_pin_format(const char *pin);
void guard_generate_salt(char out_salt[17]);

#endif
