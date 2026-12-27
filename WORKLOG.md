# Firmware work log

## [2026-12-28 00:05:37] — FW7 source release
- **Original prompt:** Publish firmware sources with licensing, hardware support and installation instructions. Exclude private information and unrelated applications.
- **Related TASKS.md item:** Public source profile and offline validation
- **Work completed:**
  1. Prepared the Linux build with a builder-supplied SSH key and no Telnet server.
  2. Built the flash container and UART receiver offline and documented the two installation paths.
- **Files changed or created:** Firmware sources, toolchain scripts, tests and documentation.
- **Verification:** Ubuntu 22.04 build passed. Kernel absr count 0. SPI model and three image tests passed. Windows generated a 2,520-byte RAM receiver. Hardware validation of this profile is pending.
- **Commit:** Initial firmware source commit in this repository.
