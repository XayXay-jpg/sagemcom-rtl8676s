# Firmware work log

## [2026-12-28 00:05:37] — FW7 source release
- **Original prompt:** Publish firmware sources with licensing, hardware support and installation instructions. Exclude private information and unrelated applications.
- **Related TASKS.md item:** Public source profile and offline validation
- **Work completed:**
  1. Prepared the Linux build with a builder-supplied SSH key and no Telnet server.
  2. Built the flash container and UART receiver offline and documented the two installation paths.
- **Files changed or created:** Firmware sources, toolchain scripts, tests and documentation.
- **Verification:** Ubuntu 22.04 build passed. Kernel absr count 0. SPI model and three image tests passed. Windows generated a 2,520-byte RAM receiver. Hardware validation of this profile is pending.
- **Commit:** cdd76ae0e248e7958e7300f935b4668d28b5dd38

## [2026-12-28 00:20:00] — FW7 RC1 keyless binary
- **Original prompt:** Publish an installable firmware image without owner keys on GitHub Releases so users can skip compilation.
- **Related TASKS.md item:** Build and audit the keyless RC1 firmware and UART kit.
- **Work completed:**
  1. Added an explicit keyless profile and opt-in owner provisioning from persistent storage. Replaced an awk-based check that failed under MIPS emulation with shell builtins.
  2. Built the image and matching UART receiver, checked the decompressed kernel and inspected the initramfs for credentials. Prepared installation notes and component sources.
- **Files changed or created:** README.md, AGENTS.md, TASKS.md, WORKLOG.md, wiki.md, scripts/noabsr-build.sh, scripts/make-rootfs.py, linux/rootfs/net-up.sh, tests/test-owner.sh.
- **Verification:** 1,376,931 bytes, 164 archive entries, no embedded authorized keys or Telnet server. QEMU BusyBox shell provisioning with a stub daemon passed five cases. SPI model and three image tests passed. No hardware writes or physical boot test.
- **Commit:** Release tag fw7-rc1.

## [2026-12-28 00:22:04] — Public release verification
- **Original prompt:** Make the prebuilt keyless firmware available through GitHub Releases.
- **Related TASKS.md item:** Build and audit the keyless RC1 firmware and UART kit.
- **Work completed:**
  1. Published the FW7 RC1 prerelease with the application image, UART kit, component source archive and SHA256SUMS.
  2. Compared public anonymous downloads against the local artifacts and removed the disposable build containers.
- **Files changed or created:** WORKLOG.md and four release assets outside the Git tree.
- **Verification:** Four HTTP 200 responses. All four downloads matched byte for byte.
- **Commit:** 2e4df86374db808235782f0bc90e5a0cc693a021
