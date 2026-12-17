/* SPDX-License-Identifier: BSD-3-Clause */
/* Exercise the private short transfer with a one-word abstract register pipeline. */
#include <assert.h>
#include <string.h>
#include "riscv_debug_progbuf.c"

riscv_debug_context_t g_rd_debug;
static uint32_t ram[16], s1, data0;
static unsigned words, cursor, commands, fail_at, idle;
static bool writing, transport_error, installed;

debug_transport_status_t debug_transport_get_status(void)
{
    return (debug_transport_status_t){.type = DEBUG_TRANSPORT_CJTAG_GPIO};
}

uint8_t rd_sbaccess_encoding(uint8_t access_size)
{
    assert(access_size == 4U);
    return 2U;
}

bool dtm_fixed_dmi_scanner_eligible(void)
{
    return true;
}

uint32_t dtm_dmi_additional_idle_cycles(void)
{
    return idle;
}

probex_status_t dtm_cjtag_control(const uint64_t *tx, uint64_t *rx, unsigned count)
{
    (void)rx;
    assert(!installed);
    assert(count == 4 && tx[3] == 0);
    for (unsigned i = 0; i < 3; ++i) {
        assert((tx[i] >> 34) == DMI_DM_PROGBUF0 + i);
    }
    return PROBER_STATUS_OK;
}

probex_status_t rd_note_pipeline_status(probex_status_t status)
{
    return status;
}

probex_status_t rd_dmi_write(uint32_t address, uint32_t value)
{
    (void)address;
    (void)value;
    assert(false);
    return PROBER_STATUS_IO_FAULT;
}

probex_status_t rd_abstract_write_register_prepared(uint16_t regno, uint8_t width, uint64_t value, bool postexec,
                                                   bool prepared)
{
    assert(prepared == installed);
    assert(regno == GPR_S0_ABSTRACT_REGNO && width == 4 && value == 0x10000 && postexec == !writing);
    if (postexec) {
        s1 = ram[cursor++];
    }
    return PROBER_STATUS_OK;
}

unsigned rd_cjtag_register_polls(void)
{
    return 1;
}

probex_status_t rd_cjtag_access_register(uint32_t command, uint64_t prefix, uint32_t *previous,
                                         unsigned *polls, probex_status_t *result)
{
    const unsigned i = commands++;
    assert(i < words && *polls == 1 + i % 2);
    *polls = 2 - i % 2;
    const uint32_t transfer = (2U << COMMAND_AARSIZE_SHIFT) | COMMAND_TRANSFER | GPR_S1_ABSTRACT_REGNO;
    assert(command == (transfer | (writing ? COMMAND_WRITE : 0U) |
                       (writing || i + 1 < words ? COMMAND_POSTEXEC : 0U)));
    if (i == fail_at) {
        if (transport_error) {
            return PROBER_STATUS_IO_FAULT;
        }
        *result = PROBER_STATUS_BUSY;
        return PROBER_STATUS_OK;
    }
    if (writing) {
        assert(!previous && (prefix >> 34) == DMI_DM_DATA0 && (prefix & 3U) == RISCV_DMI_OP_WRITE);
        ram[cursor++] = (uint32_t)(prefix >> 2);
    } else {
        if (i) {
            assert(prefix == DMI_FIXED_READ(DMI_DM_DATA0) && previous);
            *previous = data0;
        } else {
            assert(!prefix && !previous);
        }
        data0 = s1;
        if (command & COMMAND_POSTEXEC) {
            assert(cursor < words);
            s1 = ram[cursor++];
        }
    }
    *result = PROBER_STATUS_OK;
    return PROBER_STATUS_OK;
}

probex_status_t rd_dmi_read(uint32_t address, uint32_t *value)
{
    assert(address == DMI_DM_DATA0 && !writing && commands == words && fail_at == words);
    *value = data0;
    return PROBER_STATUS_OK;
}

static unsigned walk_reads;
static bool fail_walk;

static probex_status_t mock_span(const riscv_debug_read_span_t *span, uint8_t *data)
{
    assert(span->words == 1U && walk_reads < 2U);
    assert(span->address == 0x1000U + walk_reads * 4U);
    ++walk_reads;
    if (fail_walk && walk_reads == 2U) {
        return PROBER_STATUS_IO_FAULT;
    }
    probex_store_le32(data, walk_reads == 1U ? 0x1004U : 0x1000U);
    return PROBER_STATUS_OK;
}

static void test_walk(void)
{
    riscv_debug_walk_t walk = { .budget = 8U, .range_count = 1U, .path_count = 2U,
        .start = { 0x1000U }, .length = { 8U }, .paths = {
            { .source = 0U, .depth = 3U, .width = 4U },
            { .source = UINT16_MAX, .literal = 0x1000U, .depth = 1U, .width = 4U } } };
    uint8_t result[64] = { 0 };
    probex_store_le32(result, 0x1000U);
    size_t pos = 4U;
    assert(validate_walk(&walk, NULL, 0, 4U, 60U) == PROBER_STATUS_OK);
    assert(validate_walk(&walk, NULL, 0, 4U, 20U) == PROBER_STATUS_OVERFLOW);
    assert(execute_walk(&walk, result, &pos, mock_span) == PROBER_STATUS_OK);
    assert(pos == 25U && result[4] == 2U && walk_reads == 2U);
    fail_walk = true;
    pos = 4U;
    walk_reads = 0U;
    assert(execute_walk(&walk, result, &pos, mock_span) == PROBER_STATUS_IO_FAULT);
    assert(walk_reads == 2U);
    fail_walk = false;
    for (unsigned i = 0; i < 2U; ++i) {
        walk.budget = i ? 8U : 4U;
        walk.length[0] = i ? 4U : 8U;
        pos = 4U;
        walk_reads = 0U;
        assert(execute_walk(&walk, result, &pos, mock_span) == PROBER_STATUS_OK);
        assert(walk_reads == 1U && result[4] == 1U);
    }
    walk.length[0] = 3U;
    pos = 4U;
    walk_reads = 0U;
    assert(execute_walk(&walk, result, &pos, mock_span) == PROBER_STATUS_OK && !walk_reads);
    walk.paths[0].source = 1U;
    assert(validate_walk(&walk, NULL, 0, 4U, 60U) == PROBER_STATUS_INVALID_ARGUMENT);
    walk.paths[0].source = 0U;
    walk.paths[0].depth = 4U;
    assert(validate_walk(&walk, NULL, 0, 4U, 60U) == PROBER_STATUS_INVALID_ARGUMENT);
    walk_load_t load;
    assert(!walk_location(&walk, 0U, 0x1000U, 4U, &load));
    walk.start[0] = UINT32_MAX - 3U;
    walk.length[0] = 4U;
    assert(walk_location(&walk, UINT32_MAX, 0U, 1U, &load));
    assert(!walk_location(&walk, UINT32_MAX, 1U, 1U, &load));
    assert(!walk_location(&walk, UINT32_MAX, 0U, 2U, &load));
}

int main(void)
{
    test_walk();
    g_rd_debug.info.progbufsize = 3;
    assert(!cjtag_short_program(4, 68, 4) && !cjtag_short_program(4, 6, 4));
    assert(!cjtag_short_program(4, 8, 8) && !cjtag_short_program(2, 8, 4));
    idle = 19;
    assert(!cjtag_short_program(4, 16, 4));
    idle = 6;
    for (words = 1; words <= 16; ++words) {
        assert(cjtag_short_program(4, words * 4, 4));
        for (unsigned mode = 0; mode < 6; ++mode) {
            installed = mode >= 4;
            writing = !installed && (mode & 1U) != 0;
            transport_error = (mode & (installed ? 1U : 2U)) != 0;
            for (fail_at = 0; fail_at <= words; ++fail_at) {
                uint8_t bytes[66] = {0};
                cursor = commands = 0;
                for (unsigned i = 0; i < 16; ++i) {
                    ram[i] = writing ? 0U : 0x87654321U + i;
                    if (writing && i < words) {
                        probex_store_le32(bytes + 1 + 4 * i, 0x87654321U + i);
                    }
                }
                const probex_status_t rc = installed
                    ? cjtag_transfer_installed(0x10000, bytes + 1, NULL, words * 4, true)
                    : cjtag_transfer_short(0x10000, writing ? NULL : bytes + 1, writing ? bytes + 1 : NULL, words * 4);
                const bool ok = fail_at == words;
                if (ok) {
                    assert(cursor == words);
                }
                assert(rc == (ok ? PROBER_STATUS_OK : transport_error ? PROBER_STATUS_IO_FAULT : PROBER_STATUS_BUSY));
                assert(commands == (ok ? words : fail_at + 1));
                assert(bytes[0] == 0 && bytes[words * 4 + 1] == 0);
                for (unsigned i = 0; i < 16; ++i) {
                    if (writing) {
                        assert(ram[i] == (i < fail_at ? 0x87654321U + i : 0));
                    } else if (ok && i < words) {
                        assert(probex_load_le32(bytes + 1 + 4 * i) == ram[i]);
                    }
                }
            }
        }
    }
    return 0;
}
