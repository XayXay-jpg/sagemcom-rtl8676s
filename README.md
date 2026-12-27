# Sagemcom F@st 2304 ER · RTL8676S Linux firmware

Turn a F@st 2304 ER into a small, always-on Linux computer. The kernel and root filesystem boot directly from SPI NOR. Ethernet, key-only SSH and a writable JFFS2 partition let you run your own programs without rebuilding the image for each change.

**Status** · The FW7 base boots autonomously on one physical board. The public edition supports a keyless image or your own SSH public key. It disables the Telnet server, stops Ethernet setup if no valid MAC is available and fixes the update confirmation prompt. It has been built and checked offline. It has **not** been flashed or booted on a physical board in this configuration.

[Download](#download) · [Hardware](#hardware) · [Build](#build) · [First installation](#first-installation) · [Update](#update) · [Recovery](#recovery) · [Tests](#tests)

## Download

[FW7 RC1 · GitHub Releases](https://github.com/XayXay-jpg/sagemcom-rtl8676s/releases/tag/fw7-rc1) includes the following downloads. **No compilation is needed.** This is a hardware-untested prerelease for the exact board below.

| File | When to use it |
| --- | --- |
| `fw-app.bin` | Install from an existing compatible Linux system with `fw-update` or from the RAM session described below. Never send this file to a stock updater. |
| `fw7-rc1-ramboot.zip` | First installation or recovery via Windows, Tera Term and UART. Extract so the macro is at `C:\FW7\ramboot.ttl`. |
| `SHA256SUMS` | Check each download before use. On Windows run `Get-FileHash .\fw-app.bin -Algorithm SHA256`. |
| `fw7-rc1-sources.tar.gz` | Component sources, licenses, configuration and project build scripts. |

RC1 application image: **1,376,931 bytes**. SHA-256 `5281ed2d49e030ffd6ad7193893b25a089a2034e5756bbc6f160c4f3311e89c7`. For the on-device transfer check only, use MD5 `0bff942cfadcdd2fdc95e40b7c07025f`.

### Set up SSH without a rebuild

The release contains no owner or host keys. SSH stays off without an owner key. Verify any existing persistent data **before** booting. The firmware trusts an existing `/data/fw7-owner.pub`, host keys and startup scripts. Do not boot with an untrusted data partition.

1. Prepare an Ed25519 key pair on your own workstation. Keep the private key there. Copy only the first two fields of the public line, beginning with `ssh-ed25519`, with no trailing comment.
2. On the UART console of a fresh RAM session, after network initialization, run the commands below. Paste that one public line when `read` waits, then press Enter. This gives temporary access without formatting or writing the data partition.

   ```sh
   umask 077
   read -r owner
   echo "$owner" > /root/.ssh/authorized_keys
   chmod 600 /root/.ssh/authorized_keys
   dropbear -R -s
   ```

3. Test key-only SSH from your isolated LAN before proceeding. Check the console if DHCP has not completed. If the device already has a trusted JFFS2 partition mounted at `/data`, save the tested public key there with the following commands. First check that you are not replacing someone else's key.

   ```sh
   mount
   cp /root/.ssh/authorized_keys /data/fw7-owner.pub
   chmod 600 /data/fw7-owner.pub
   sync
   ```

4. If there is no persistent partition yet, plan to use UART again after flashing. See [Persistent storage](#persistent-storage) before initializing it. On upgrades, provision `/data/fw7-owner.pub` on the existing trusted mount **before** flashing, or keep UART available. Old built-in login keys disappear on upgrade. A reboot loads the persistent key. Replacing the file alone does not revoke a key already active in RAM.

## Hardware

Only the following combination has been tested with the FW7 base. Check the actual board, flash ID, boot log and partition boundaries. A similar case, product name or Realtek chip number alone is insufficient.

| Part | Reference board |
| --- | --- |
| Model | Sagemcom F@st 2304 ER |
| SoC | Realtek RTL8676S, chip ID `0x6333`, PRId `0xdc01` |
| CPU | RLX5281-compatible, big-endian MIPS, O32, soft float |
| RAM | 16 MiB |
| SPI NOR | KH25L3233F, JEDEC `C2 20 16`, 4 MiB, 4 KiB sectors |
| Bootloader | `VERIWAVE_00.01.04a-rc`, prompt `<RTL867X>` |
| Ethernet | Integrated RLE0412 switch, ports 0–4 share one LAN |
| Console | UART1, 115200 baud, 8N1, no flow control |

Other revisions, flash geometries and bootloaders are unverified. The JEDEC table lists chips the driver can identify. It does not establish board compatibility.

### What runs on the board

- Linux 2.6.30.9 with board-specific UART, CPU and Ethernet patches. The compiler wrapper avoids the unsupported `absr` instruction in the kernel.
- BusyBox 1.6.1 and a compressed initramfs. Changes outside mounted persistent storage disappear on reboot.
- A source-built SPI NOR driver with timeouts, locking, protected regions and read-back checks. The updater looks up the partition by name.
- DHCP on `eth0`, Dropbear 2022.83, SCP, a serial console, vi, Kilo, hardware configuration and flash utilities.

**Use an isolated, trusted LAN.** This legacy kernel has no netfilter firewall. The serial console opens a privileged shell. Keep all ports off the public Internet and protect physical access. The switch bridges the ports together. The firmware does not provide a WAN firewall, NAT gateway, Wi-Fi access point or DSL modem service.

### Flash map

Offsets are relative to the chip. End offsets are exclusive.

| MTD | Start | End | Size | Purpose |
| --- | --- | --- | ---: | --- |
| `mtd1` | `0x000000` | `0x010000` | 64 KiB | Bootloader, board identity and calibration, protected |
| `mtd2` | `0x010000` | `0x200000` | 1,984 KiB | Firmware application image |
| `mtd3` | `0x200000` | `0x3F0000` | 1,984 KiB | Persistent data |
| `mtd4` | `0x3F0000` | `0x400000` | 64 KiB | Factory software configuration, protected |

`mtd0` spans the whole chip. **Never write the application image to the whole chip.** Leave boot and configuration protection enabled. The stock system can use the space differently.

## Build

Use an isolated x86-64 Linux environment with 32-bit compatibility and a case-sensitive filesystem. Ubuntu 22.04 was used for the offline build. Use short paths without spaces. Run the SDK as an unprivileged user. Start in the repository root.

```sh
sudo apt-get update
sudo apt-get install build-essential libc6-i386 lib32z1 lib32stdc++6 python3 \
    git curl ca-certificates openssh-client patch bc bzip2 xz-utils file perl
python3 scripts/fetch-sources.py
curl -fL https://cdn.kernel.org/pub/linux/kernel/v2.6/linux-2.6.30.9.tar.xz \
    -o research/linux-2.6.30.9.tar.xz
curl -fL https://matt.ucc.asn.au/dropbear/releases/dropbear-2022.83.tar.bz2 \
    -o research/dropbear-2022.83.tar.bz2
```

The fetcher exports RSDK and the vendor kernel and BusyBox from [RTL8677 at the pinned revision](https://github.com/Frak8/RTL8677/tree/258cd6120e1789633ec2cbbc45d1a1412b4e1055). The build checks SHA-256 digests before using the archives. The upstream Linux archive supplies the MTD core. If any digest fails, stop and investigate the inputs.

**Configure your own login.** On your workstation, create a dedicated Ed25519 key if needed. Keep the private key outside the build environment. Transfer only its public file to the builder. Replace the example public file path below with yours.

```sh
awk 'NR == 1 {print $1, $2}' "$HOME/router.pub" > linux/rootfs/authorized_keys
ssh-keygen -lf linux/rootfs/authorized_keys
sh scripts/noabsr-build.sh
python3 scripts/make-flash-image.py release-fw7/binaries \
    --out release-fw7/flash/fw-app.bin --text 'Linux fw7 public'
sha256sum release-fw7/flash/fw-app.bin
cat release-fw7/flash/fw-app.json
```

Check the key fingerprint against your workstation. The build requires one comment-free public key. Anyone holding the matching private key has root access to **every device running that image**. Keep the resulting image private. For the public build, omit the key file entirely and run `KEYLESS=1 sh scripts/noabsr-build.sh` instead. Use `--text 'Linux FW7 rc1'` when packaging RC1.

For a second build use a fresh checkout and a new work directory, e.g. `NOABSR_WORK="$HOME/rtl8676-build-2" sh scripts/noabsr-build.sh`. Inspect `release-fw7/logs/` if a step fails. Wait for `NOABSR_BUILD_COMPLETE` before packaging.

| Output | Use |
| --- | --- |
| `release-fw7/binaries/kernel.elf` and `kernel.img` | Matched pair for preparing a RAM boot |
| `release-fw7/flash/fw-app.bin` | VERIWAVE application container for `fw-update` |
| `release-fw7/flash/fw-app.json` | Image length, checksums and entry addresses |

## First installation

**Before writing anything**, obtain two independent full 4 MiB reads of your own chip using a trusted read-only method or compatible external programmer. Compare them byte for byte with `cmp` and record their SHA-256 hashes. Keep copies offline. They contain private factory settings. Have a working UART console, stable power and a tested recovery method. Stop if the hardware or backup cannot be verified.

The stock firmware has no `fw-update`. First boot the new kernel in RAM. The procedure below is specific to the reference bootloader. Never upload `fw-app.bin` through the stock admin interface or use the monitor's built-in flash transfer commands. Some monitor commands erase flash automatically.

1. **Prebuilt kit** — Extract the verified ZIP as described under [Download](#download), then skip to step 3. **Building your own receiver** — Copy the matched kernel pair from Linux to `release-fw7/binaries/` in a Windows checkout of the same revision. Use a short ASCII path without quotes or percent signs. Install Python 3.12, Capstone 5.0.7 and LLVM with the MIPS backend, LLD, llvm-nm and llvm-objcopy. In PowerShell, point `LLVM_BIN` at the directory containing the executables.

   ```powershell
   py -3.12 -m venv .venv
   .\.venv\Scripts\python.exe -m pip install capstone==5.0.7
   $env:LLVM_BIN = Split-Path (Get-Command clang.exe).Source
   .\.venv\Scripts\python.exe tools\ramboot\build.py
   ```

2. Check that the generator succeeds. It builds a receiver tied to this kernel's size and CRC32. Regenerate after every rebuild or path change. Inspect the generated macro and paths before use.
3. Disconnect Ethernet. Verify the UART pinout and logic level for your board. Use a compatible USB–TTL adapter with common ground and crossed TX/RX. Leave the adapter power pin disconnected. In Tera Term use the serial settings above, transmit newline **CR**, local echo off. Press Esc at power-on and confirm the exact loader and prompt.
4. Choose **Control → Macro** and open `C:\FW7\ramboot.ttl` for the kit or the generated `tools/ramboot/ramboot.ttl` for your build. Leave the terminal untouched during transfer. The macro starts the RAM receiver and sends the raw kernel via XMODEM. It never invokes a flash writer. Linux startup can mount existing storage and run persistent scripts. Use only a trusted board and data partition.
5. Check the serial boot log, `uname -a`, `cat /proc/mtd`, `free` and `mount`. Confirm the driver reports the expected chip. Test a second RAM boot before installing. If any check fails, stop here.
6. Connect only to an isolated DHCP LAN. Check `ifconfig eth0` and `cat /tmp/net-up.log`. For RC1, follow [SSH setup](#set-up-ssh-without-a-rebuild). Verify SSH access and the host key over a trusted channel. Continue with **Update** while running from RAM.

## Update

Use this procedure from the RAM session above or a compatible installed FW7 system. Back up persistent data separately. The updater erases the entire firmware partition. There is no second boot slot.

On the workstation, compare the SHA-256 and size with [Download](#download) or your locally generated JSON. For RC1, place the verified file at `release-fw7/flash/fw-app.bin` or adjust the SCP path. Set `ROUTER` to the verified DHCP hostname or address. Use your existing login key for transfer. Dropbear expects legacy SCP.

```sh
scp -O release-fw7/flash/fw-app.bin "root@${ROUTER}:/tmp/fw-app.bin"
ssh "root@${ROUTER}"
```

On the device, review the partition names and sizes again. Replace `IMAGE_MD5` below with the 32 hexadecimal characters from `image_md5` in your own JSON or the RC1 MD5 above. MD5 here checks transfer and read-back integrity only. It cannot authenticate an image.

```sh
cat /proc/mtd
md5sum /tmp/fw-app.bin
fw-update /tmp/fw-app.bin IMAGE_MD5
```

Confirm with `yes` only if the target is exactly the expected `firmware` partition and the checksum agrees. Wait for **`fw-update: OK`**. Only after success, run `sync`, power-cycle and check the boot log, Ethernet and SSH using the key for the new build.

### Persistent storage

Check `mount` first. The boot script tries to mount an existing JFFS2 filesystem. If you have verified that the entire data partition is disposable and backed it up, `/etc/data-up.sh format` erases it and creates a fresh filesystem. Never use this as a troubleshooting shortcut. Persistent SSH host keys live in `/data/dropbear`. Without persistent storage, expect new host keys after a reboot. Verify each change independently.

## Recovery

- **Write or read-back failure** — Keep power on and the working shell open. Check the transfer, partition and image again. Retry only with a verified image. A failed write can leave an unbootable system.
- **No boot after a power cycle** — With Ethernet disconnected, interrupt the loader and repeat the RAM boot using a known-good matched build. Verify the partition map before retrying the update.
- **No loader prompt** — Stop. Use qualified hardware recovery with your own verified backup. Never substitute a dump from another unit.

## Tests

Run on a host without a connected device.

```sh
python3 -m unittest discover -s tests -v
gcc -Wall -Wextra -DSF_TEST_MODEL -Ilinux/mtd tests/test_flash.c \
    linux/mtd/rtl8676_sf_core.c linux/mtd/rtl8676_sf_ids.c -o /tmp/test_flash
/tmp/test_flash
```

The tests cover container checksums, image layout and limits, simulated SPI operations, timeouts and protected ranges. The build also checks ELF layout, embedded initramfs integrity and unsupported instructions. These checks cannot establish compatibility with another board.

See [architecture](wiki.md) and [contributor instructions](AGENTS.md). Report problems with a board revision and redacted diagnostic excerpts. Keep complete logs, images and backups private.

## License

[MIT](LICENSE) for original project material unless otherwise specified. The kernel components and some tools retain GPLv2 terms. Kilo retains its BSD license. See [component notices](NOTICE.md).
