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

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ppc-mac-gpu/vp/select-outside-the-vector",
                    test_select_outside_the_vector);
    return g_test_run();
}
