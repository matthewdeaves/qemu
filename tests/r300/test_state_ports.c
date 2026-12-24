/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The stock Panther ATI driver uploads PVS code/constants through 0x2204. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../hw/display/r300/r300_state.h"

/* Entries in r300_regnames.h. */
#define R300_NAMED_REGS 355

/* The index comes from the guest and reaches past the end of the memory. */
static void test_limits(void)
{
    static R300State st, before;
    const uint32_t end = R300_PVS_MEM_VECS * 4;

    r300_state_reset(&st);
    /* The last vector is written whole, the dword after it is not. */
    r300_state_write(&st, R300_VAP_PVS_VECTOR_INDX_REG,
                     R300_PVS_MEM_VECS - 1);
    for (unsigned i = 0; i < 4; i++) {
        r300_state_write(&st, R300_VAP_PVS_UPLOAD_DATA, 0xA0 + i);
        assert(st.pvs_mem[end - 4 + i] == 0xA0 + i);
    }
    assert(st.pvs_upload_dw == end);
    r300_state_write(&st, R300_VAP_PVS_UPLOAD_DATA, 0xBAD);
    assert(st.pvs_upload_dw == end + 1);
    assert(st.pvs_mem[end - 1] == 0xA3);

    /* The index keeps 11 bits. */
    r300_state_write(&st, R300_VAP_PVS_VECTOR_INDX_REG, 0xFFFFFFFF);
    assert(st.pvs_upload_dw == 0x7FF * 4);
    r300_state_write(&st, R300_VAP_PVS_UPLOAD_DATA, 0xBAD);
    assert(st.pvs_upload_dw == 0x7FF * 4 + 1);

    /* Registers outside the window change nothing. */
    assert(!r300_state_owns(R300_REG_BASE - 4));
    assert(r300_state_owns(R300_REG_BASE));
    assert(r300_state_owns(R300_REG_END - 4));
    assert(!r300_state_owns(R300_REG_END));
    before = st;
    r300_state_write(&st, R300_REG_BASE - 4, 1);
    r300_state_write(&st, R300_REG_END, 1);
    r300_state_write(&st, 0, 1);
    r300_state_write(&st, 0xFFFFFFFC, 1);
    assert(!memcmp(&before, &st, sizeof(st)));
    r300_state_write(&st, R300_REG_BASE, 7);
    r300_state_write(&st, R300_REG_END - 4, 9);
    assert(r300_reg(&st, R300_REG_BASE) == 7);
    assert(r300_reg(&st, R300_REG_END - 4) == 9);
}

/* The lookup halves the table, so every entry must be found by address. */
static void test_names(void)
{
    unsigned named = 0;
    uint32_t last = 0;

    for (uint32_t a = R300_REG_BASE; a < R300_REG_END; a += 4) {
        const char *n = r300_reg_name(a);
        if (n) {
            assert(*n);
            named++;
            last = a;
        }
    }
    assert(named == R300_NAMED_REGS);
    assert(last);
    assert(!strcmp(r300_reg_name(R300_VAP_PVS_UPLOAD_DATA),
                   "R300_VAP_PVS_UPLOAD_DATA"));
    assert(!r300_reg_name(R300_REG_BASE - 4));
    assert(!r300_reg_name(R300_REG_END));
}

int main(void)
{
    const uint32_t instruction[4] = {
        0x00100201, 0x00d10002, 0x00d10001, 0x00d10009
    };
    const uint32_t constant[4] = { 0x3f800000, 0, 0, 0 };
    const uint32_t ports[2] = {
        R300_VAP_PVS_UPLOAD_DATA_LEGACY, R300_VAP_PVS_UPLOAD_DATA
    };
    for (unsigned port = 0; port < 2; port++) {
        R300State st;
        r300_state_reset(&st);
        r300_state_write(&st, R300_VAP_PVS_VECTOR_INDX_REG, 0);
        for (unsigned i = 0; i < 4; i++) {
            r300_state_write(&st, ports[port], instruction[i]);
            assert(st.pvs_mem[i] == instruction[i]);
        }
        r300_state_write(&st, R300_VAP_PVS_VECTOR_INDX_REG, 512);
        for (unsigned i = 0; i < 4; i++) {
            r300_state_write(&st, ports[port], constant[i]);
            assert(st.pvs_mem[512 * 4 + i] == constant[i]);
        }
        assert(st.pvs_upload_dw == 513 * 4);
        assert(st.pvs_gen == 8);
        /* Both addresses feed the same cursor, rather than two banks. */
        r300_state_write(&st, ports[1 - port], 0x12345678);
        assert(st.pvs_mem[513 * 4] == 0x12345678);
        assert(st.pvs_mem[0] == instruction[0]);
    }
    test_limits();
    test_names();
    puts("R300 PVS upload ports, limits and names passed");
    return 0;
}
