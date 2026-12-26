/*
 * The mac99 these qtests are written for.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef QTEST_MAC99_G4_H
#define QTEST_MAC99_G4_H

/*
 * The CPU chooses the machine: with qemu-system-ppc64's own default, a 970,
 * mac99 is a G5 with a U3 bridge and has no Uni-North at 0xf2800000.  Name
 * the G4, so that both binaries run the same machine.
 */
#define MAC99_G4    "-M mac99 -cpu 7400_v2.9"

#endif
