/* SPDX-License-Identifier: Apache-2.0 */
#ifndef SAFETY_RESET_HISTORY_INTERNAL_H
#define SAFETY_RESET_HISTORY_INTERNAL_H

#include "safety/reset_history.h"

/* Boot replay only, after validation of the retained intent and journal. */
void safety_reset_history_restore_brownout(volatile safety_reset_history_t *history, uint32_t count);
#endif
