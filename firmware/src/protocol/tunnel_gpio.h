/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef PROBEX_TUNNEL_GPIO_H
#define PROBEX_TUNNEL_GPIO_H

#include "tunnel_dispatch.h"

probex_status_t tunnel_gpio_handle(probex_session_t *, const tunnel_frame_t *, tunnel_reply_t *);
void tunnel_gpio_poll(void);
void tunnel_gpio_reset(void);
extern uint32_t g_probex_gpio_leased;
extern uint32_t g_probex_gpio_running;

static inline bool tunnel_gpio_running(void)
{
    return g_probex_gpio_running != 0U;
}

#endif
