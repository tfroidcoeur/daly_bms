/*
 * fake_source.h - synthetic Sevcon temperature samples (CONFIG_COOLER_FAKE_DATA).
 *
 * Stands in for the CAN link on the bench. Feeds cooler_on_sample() only; it
 * never touches a GPIO or the CAN controller.
 */
#pragma once

#include <stdint.h>

#include "cooler.h"

void fake_source_init(uint32_t now_ms);

/* Call every loop with the cooler lock held; delivers a sample every 250 ms
 * (none during the dropout). */
void fake_source_poll(cooler_t *cooler, uint32_t now_ms);
