# Firmware development

Only use offline host tests by default. Never write hardware without specific authorization. Keep both protected partitions locked. Never publish keys, logs, personal builds or device data. Publish only explicitly requested, inspected keyless artifacts as release assets. No special agent dependency is required. SpannerCG Safe may index public sources locally with the repository exclusions.

For binary releases use a clean checkout, omit authorized_keys, set `KEYLESS=1` for the build and inspect the resulting initramfs. Run `sh tests/test-owner.sh release-fw7/binaries/busybox.elf` with qemu-user and OpenSSH installed.

Use the Ubuntu x86-64 environment and exact prerequisites in [README](README.md). Entry points from the repository root:

```sh
python3 -m unittest discover -s tests -v
gcc -Wall -Wextra -DSF_TEST_MODEL -Ilinux/mtd tests/test_flash.c linux/mtd/rtl8676_sf_core.c linux/mtd/rtl8676_sf_ids.c -o /tmp/test_flash
/tmp/test_flash
sh scripts/noabsr-build.sh
python3 scripts/make-flash-image.py release-fw7/binaries --out release-fw7/flash/fw-app.bin --text 'Linux fw7 public'
```

The cross-compiler wrapper uses `-march=4181 -Wa,-march=5281 -O2`. Keep the kernel instruction audit enabled. On Windows, use Python 3.12 and LLVM as described in the README for the optional UART build. Never check in generated Tera Term files.
