PowerMac family boards (``g3beige``, ``mac99``)
==================================================================

Use the executable ``qemu-system-ppc`` to simulate a complete PowerMac
PowerPC system.

- ``g3beige``              Heathrow based PowerMac
- ``mac99``                Mac99 based PowerMac

Supported devices
-----------------

QEMU emulates the following PowerMac peripherals:

 *  UniNorth or Grackle PCI Bridge
 *  PCI VGA compatible card with VESA Bochs Extensions
 *  2 PMAC IDE interfaces with hard disk and CD-ROM support
 *  NE2000 PCI adapters
 *  Non Volatile RAM
 *  VIA-CUDA with ADB keyboard and mouse.


ATI Radeon 9700 PRO
-------------------

``-device ati-radeon-9700`` (PCI ``1002:4e44``) is a graphics card for
``mac99`` that Mac OS X's own ATI drivers run unmodified.  It is experimental.

* 3D is drawn only on a macOS host with Metal.  On other hosts the card has no
  3D, Mac OS 9 reaches its desktop and Mac OS X does not: use ``-vga std``
  there.
* It needs an OpenBIOS patched for the card, an NDRV loader and a boot command
  that names the card to the guest (the first two are not part of QEMU), and
  ``-global uni-north-pci.agp-capable=on``.
* Migration and snapshots carry the registers and 3D state, not the host's
  textures and pipelines.

``README.radeon-9700.md`` at the top of the source tree has the command line,
the firmware's sources, the guests tried and the known problems.

The ``mac99`` and ``g3beige`` machines also have the Screamer sound chip
(playback only).

Missing devices
---------------

 * To be identified

Firmware
--------

Since version 0.9.1, QEMU uses OpenBIOS https://www.openbios.org/ for
the g3beige and mac99 PowerMac and the 40p machines. OpenBIOS is a free
(GPL v2) portable firmware implementation. The goal is to implement a
100% IEEE 1275-1994 (referred to as Open Firmware) compliant firmware.
