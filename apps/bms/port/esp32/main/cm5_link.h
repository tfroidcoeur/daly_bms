/*
 * The BMS node's side of the CM5 dashboard link (docs/dash/link-protocol.md):
 * one `bms` line a second plus hello, on UART1, from a low-priority task.
 * With CONFIG_LIER_CM5_LINK=n these are empty inlines.
 */
#ifndef CM5_LINK_H
#define CM5_LINK_H

#include <stdint.h>

#include "bms_model.h"
#include "sdkconfig.h"

#ifdef CONFIG_LIER_CM5_LINK
/* Starts the UART and the task. Call once. */
void cm5_link_start(void);
/* Hands the task a copy of the model. Cheap, never blocks: if the task holds
 * the copy right now, this round is skipped. Call from the CAN loop. */
void cm5_link_publish(const system_model_t *m);
#else
static inline void cm5_link_start(void) {}
static inline void cm5_link_publish(const system_model_t *m) { (void)m; }
#endif

#endif /* CM5_LINK_H */
