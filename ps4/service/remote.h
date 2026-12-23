/* Playtime Guard for PS4 - Optional remote control client for GoldHEN payloads.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * When /data/playtime-guard/remote.json exists, this module registers the console
 * with the Playtime Guard cloud server and polls it over HTTP.  The loopback API
 * on 127.0.0.1:34288 keeps working as before.
 */
#ifndef PGUARD_REMOTE_H
#define PGUARD_REMOTE_H

#include "guard.h"

void guard_remote_run(GuardEngine *engine, int (*monotonic_ms_fn)(int64_t *));
bool guard_remote_config_exists(void);

#endif
