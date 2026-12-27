# Firmware layout

The board profile and partition offsets are in [README](README.md). The host runs the toolchain. UART and Ethernet are separate target interfaces.

- `scripts/fetch-sources.py` exports the pinned SDK tree. `scripts/noabsr-build.sh` builds userspace, then delegates to `scripts/build-linux.sh`. The latter prepares the vendor tree, applies board patches and embeds a newc archive in the kernel.
- `linux/configs` holds the BusyBox and kernel settings. The last kernel fragment defines the MTD command line. The big-endian kernel runs at `0x80010000`.
- `linux/mtd` separates MTD locking and partition policy from the SPI protocol and JEDEC table. SFCSR at `0xB8001208` selects the chip, byte count and ready bit. SFDR at `0xB800120C` transfers up to four bytes, most significant byte first. The model in `tests` exercises the protocol without hardware.
- `linux/rootfs/init` mounts virtual filesystems. The boot scripts try JFFS2, start Ethernet and run the optional persistent script. Network setup and the script run asynchronously. `linux/userspace` contains the flash tools, diagnostics and editor.
- `scripts/make-flash-image.py` adds a 64-byte big-endian header and a known-length LZMA stream. The loader jumps to the kernel trampoline. `tools/ramboot` instead sends the raw kernel to RAM using a receiver at `0x80400000`, XMODEM-128 and a final CRC32 check. Neither host build command accesses a physical device.

The keyless profile omits authorized_keys at packaging. Before starting Dropbear, net-up checks for one Ed25519 public line in /data/fw7-owner.pub if no key is already active. The owner file must be trusted. Host keys are generated on the target.
