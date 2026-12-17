// SPDX-License-Identifier: BSD-3-Clause
#include <assert.h>
#include "akalink_lite/vtref.h"

int main(void)
{
    akalink_vtref_t v = {0};
    assert(v.status.io_mv == 0U);
    assert(!akalink_vtref_update(&v, true, 1700U));
    assert(v.status.io_mv == 1700U);
    assert(v.status.valid && !v.status.port_enabled);
    assert(!akalink_vtref_update(&v, true, 5000U));
    assert(v.status.io_mv == 5000U);
    assert(v.status.matched && v.status.port_enabled);
    assert(!akalink_vtref_update(&v, true, 1699U));
    assert(!akalink_vtref_update(&v, false, 0U));
    assert(v.status.port_enabled);
    assert(akalink_vtref_update(&v, true, 5001U));
    assert(!v.status.port_enabled && v.status.valid && v.status.vref_mv == 5001U);
    assert(!akalink_vtref_update(&v, false, 0U));
    assert(!akalink_vtref_update(&v, true, 3300U));
    assert(!akalink_vtref_update(&v, false, 0U));
    assert(!akalink_vtref_update(&v, true, 3300U));
    assert(!v.status.matched);
    assert(!akalink_vtref_update(&v, true, 3300U));
    assert(v.status.matched);
    assert(!akalink_vtref_update(&v, false, 0U));
    assert(!akalink_vtref_update(&v, false, 0U));
    assert(akalink_vtref_update(&v, false, 0U));
    assert(!v.status.valid && !v.status.port_enabled && v.status.vref_mv == 0U);
    assert(v.status.io_mv == 0U);
    assert(!akalink_vtref_update(&v, false, 0U));
    return 0;
}
