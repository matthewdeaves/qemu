/*
 * The R200 vertex program run on the CPU: what the two swizzle selects
 * without a meaning read.  A guest writes all three bits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/display/ppc_mac_gpu_vp.h"

static void test_select_outside_the_vector(void)
{
    static float constants[PPC_MAC_GPU_VP_CONSTS][4];

    for (unsigned sel = 6; sel < 8; sel++) {
        static const uint8_t classes[] = {
            VP_SRC_TEMP, VP_SRC_ATTR, VP_SRC_CONST
        };

        for (unsigned k = 0; k < ARRAY_SIZE(classes); k++) {
            PPCMacGPUVPState st = { .constant = constants };
            PPCMacGPUVPInst in = {
                .op = 3 /* add */, .dst_class = VP_DST_POS, .write = 0xf,
                .sources = 2,
            };

            /* what lies past the vector that the select was read from */
            for (int c = 0; c < 4; c++) {
                st.temp[1][c] = st.in[1][c] = constants[1][c] = 7.0f;
            }
            for (int i = 0; i < 2; i++) {
                in.src[i].class = classes[k];
                for (int c = 0; c < 4; c++) {
                    in.src[i].select[c] = sel;
                }
            }
            ppc_mac_gpu_vp_run(&st, &in, 1);
            for (int c = 0; c < 4; c++) {
                g_assert_cmpfloat(st.out_pos[c], ==, 0.0f);
            }
        }
    }
}

static void test_address_register_from_nan(void)
{
    static float constants[PPC_MAC_GPU_VP_CONSTS][4];
    PPCMacGPUVPState st = { .constant = constants };
    PPCMacGPUVPInst in[2] = {
        { .op = 13 /* arl */, .dst_class = VP_DST_ADDR, .write = 0xf,
          .sources = 1, .src[0] = { .class = VP_SRC_ATTR } },
        { .op = 3 /* add */, .dst_class = VP_DST_POS, .write = 0xf,
          .sources = 2,
          .src[0] = { .class = VP_SRC_CONST, .index = 5, .relative = true },
          .src[1] = { .class = VP_SRC_TEMP,
                      .select = { 4, 4, 4, 4 } /* zero */ } },
    };

    for (int c = 0; c < 4; c++) {
        in[0].src[0].select[c] = c;
        in[1].src[0].select[c] = c;
        st.in[0][c] = __builtin_nanf("");
        constants[5][c] = 5.0f;
    }
    ppc_mac_gpu_vp_run(&st, in, 2);
    for (int c = 0; c < 4; c++) {
        g_assert_cmpfloat(st.out_pos[c], ==, 5.0f);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ppc-mac-gpu/vp/select-outside-the-vector",
                    test_select_outside_the_vector);
    g_test_add_func("/ppc-mac-gpu/vp/address-register-from-nan",
                    test_address_register_from_nan);
    return g_test_run();
}
