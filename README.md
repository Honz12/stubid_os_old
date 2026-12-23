# Limine C Template

This repository will demonstrate how to set up a basic x86-64 kernel in C using
Limine.

It is recommended to cross reference the contents of this repository with
[the Limine Bare Bones](https://osdev.wiki/wiki/Limine_Bare_Bones) OSDev wiki
page.

## How to use this?

### Dependencies

Any `make` command depends on GNU make (`gmake`) and is expected to be run
using it. This usually means using `make` on most GNU/Linux distros, or `gmake`
on other non-GNU systems.

All `make all*` targets depend on a GNU-compatible C toolchain capable of
generating x86-64 ELF objects. Usually `gcc/binutils` or `clang/llvm/lld`
provided by any x86-64 UNIX like (including Linux) distribution will suffice.

Building also requires `git`, used to fetch the kernel's dependencies (see
`kernel/get-deps`), `curl`, used to download the Limine release and the EDK2
OVMF firmware images, and a C compiler for the host (`cc` by default, see the
`HOST_CC` `make` variable), used to build the `limine` host utility.

Additionally, building an ISO with `make all` requires `xorriso`, and building
a HDD/USB image with `make all-hdd` requires `sgdisk` (usually from `gdisk` or
`gptfdisk` packages) and `mtools`.

Assembly files with the `*.S` extension are built using the same toolchain as
the C sources. Only `*.asm` files, of which the template ships none, require
`nasm`. The `run` targets require `qemu`.

### Toolchain selection

The `TOOLCHAIN` and `TOOLCHAIN_PREFIX` `make` variables can be used to set the
toolchain. `TOOLCHAIN` can be set to `llvm` to use Clang/LLVM.

For example:
```
make TOOLCHAIN=llvm
```
or:
```
make TOOLCHAIN_PREFIX=x86_64-elf-
```

The kernel is linked through the compiler driver, using its default linker for
GCC and LLD for Clang. A different linker can be picked by adding a `-fuse-ld=`
option to `LDFLAGS`.

Link-time optimisation can be enabled by adding `-flto` to `CFLAGS`, for
example:
```
make CFLAGS='-g -O2 -pipe -flto'
```

### Makefile targets

Running `make all` will compile the kernel (from the `kernel/` directory) and
then generate a bootable ISO image.

Running `make all-hdd` will compile the kernel and then generate a raw image
suitable to be flashed onto a USB stick or hard drive/SSD.

Running `make run` will build the kernel and a bootable ISO (equivalent to make
all) and then run it using `qemu` (if installed).

Running `make run-hdd` will build the kernel and a raw HDD image (equivalent to
make all-hdd) and then run it using `qemu` (if installed).

The `run-uefi` and `run-hdd-uefi` targets are equivalent to their non `-uefi`
counterparts except that they boot `qemu` using a UEFI-compatible firmware.

### Serial debugging

The kernel logs boot checkpoints and decoded key codes to COM1 (`0x3F8`) at
115200 baud. To capture them with QEMU:

```
qemu-system-x86_64 -M q35 -m 1G -cdrom template.iso -boot d -display none \
    -no-reboot -serial file:/tmp/opencode/serial.log
```

In another terminal, follow the log with:

```
tail -f /tmp/opencode/serial.log
```

For formatted COM1 output from kernel code:

```c
#include "hardware/serial.h"
#include "libs/stdio.h"

struct io_stream com;
serial_get_stream(&com);
fprintf(&com, "value=%d ptr=%p\n", value, ptr);
```

The returned stream is write-only; `fgetc()` on it returns -1.

### Block devices (sector reading)

`kernel/src/hardware/block.h` exposes `struct block_dev`, two preconfigured
devices (`iso_dev`, `disk_dev`), `block_init_dev()`, and `read_sector()`:

```c
#include "hardware/block.h"

block_init_dev(&iso_dev);
uint8_t sector[iso_dev.sector_size];
if (read_sector(&iso_dev, 16, sector) == 0) {
    // ...
}
```

`read_sector(dev, lba, dest)` returns `0` on success and `1` on failure,
retrying automatically up to 3 attempts. `dest` must hold at least
`dev->sector_size` bytes (2048 for the ISO, 512 for the disk). Call
`block_init_dev()` first; it probes the device and resolves its backend.

`iso_dev` defaults to `BLOCK_DEV_ISO`, which auto-detects a legacy IDE/ATAPI
CDROM (`./run` uses QEMU's default i440FX machine) or an AHCI ATAPI CDROM
(`qemu -M q35`). To target a specific controller/channel, set `dev->type` to
`BLOCK_DEV_ATAPI` or `BLOCK_DEV_AHCI_ATAPI` and edit the `io_base`/`ctrl_base`/
`drive` or `pci_bus`/`pci_slot`/`pci_func`/`ahci_port` fields before
`block_init_dev()`. `disk_dev` defaults to `BLOCK_DEV_ATA` on the primary IDE
channel (master, 512-byte sectors).
