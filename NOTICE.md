# Licensing and provenance

The [MIT license](LICENSE) applies to original project code and documentation unless a file or component specifies another license. Copyright notices in individual files remain in effect.

| Component | Terms |
| --- | --- |
| Linux driver, MTD integration files under `linux/mtd`, kernel patches under `linux/patches`, SPI model and C tests, `hwconfig` and `mtderase` | [GPL version 2](LICENSES/GPL-2.0.txt) |
| Kilo editor by Salvatore Sanfilippo | [BSD 2-Clause](linux/userspace/kilo/LICENSE) |
| Linux, BusyBox, Dropbear, RSDK, uClibc and vendor BSP | See upstream licenses and notices in the component source bundle. The RSDK toolchain is obtained separately. |

The release uses statically linked uClibc (LGPL 2.1). Its source and configuration are in the release source bundle. The application sources and build scripts are included for rebuilding and relinking. Modifications for personal use and reverse engineering for debugging such changes are permitted under those terms.

No license to vendor binaries, trademarks or third-party SDK material is granted by this project. Check the terms for each component before redistributing any built image, including source distribution obligations. This independent project has no affiliation with Sagemcom or Realtek.
