# Nuke built-in rules.
.SUFFIXES:

# Delete the target of a failed recipe.
.DELETE_ON_ERROR:

# Default user QEMU flags. These are appended to the QEMU command calls.
QEMUFLAGS := -m 2G
QEMU_MACHINE := -M q35
QEMU_CPU :=
# Uncomment this line and comment out/remove the xHCI/USB keyboard/mouse
# block below if the kernel does not support xHCI/USB and wants legacy
# PS/2 keyboard and mouse instead.
#QEMU_DEVICES :=
QEMU_DEVICES := \
    -device qemu-xhci \
    -device usb-kbd \
    -device usb-mouse

override QEMUFLAGS := \
    $(QEMU_MACHINE) \
    $(QEMU_CPU) \
    $(QEMU_DEVICES) \
    $(QEMUFLAGS)
override QEMU_UEFI_FW := \
    -drive if=pflash,unit=0,format=raw,file=edk2-ovmf-bins/ovmf-code-x86_64.fd,readonly=on

override IMAGE_NAME := template

# User controllable size of the HDD image, in MiB.
HDD_SIZE := 64

# Internal HDD geometry that should not be changed by the user. Older mtools
# require one; 64 heads of 32 sectors make a cylinder exactly 1 MiB in size.
override HDD_HEADS := 64
override HDD_SECTORS_PER_TRACK := 32
override HDD_CYLINDER_SECTORS := $(shell echo $$(( $(HDD_HEADS) * $(HDD_SECTORS_PER_TRACK) )))

# Internal HDD partition layout that should not be changed by the user. sgdisk
# lays the partition out as GPT before converting the table to MBR, so the
# first and last cylinders are left to the GPT structures.
override HDD_PART_START := $(HDD_CYLINDER_SECTORS)
override HDD_PART_SECTORS := $(shell echo $$(( ($(HDD_SIZE) - 2) * $(HDD_CYLINDER_SECTORS) )))
override HDD_PART_END := $(shell echo $$(( $(HDD_PART_START) + $(HDD_PART_SECTORS) - 1 )))
override HDD_PART_OFFSET := $(shell echo $$(( $(HDD_PART_START) * 512 )))

# Toolchain for building the 'limine' executable for the host.
HOST_CC := cc
HOST_CFLAGS := -g -O2 -pipe
HOST_CPPFLAGS :=
HOST_LDFLAGS :=
HOST_LIBS :=

.PHONY: all
all: $(IMAGE_NAME).iso

.PHONY: all-hdd
all-hdd: $(IMAGE_NAME).hdd

.PHONY: run
run: $(IMAGE_NAME).iso
	qemu-system-x86_64 \
		-cdrom $(IMAGE_NAME).iso \
		-boot d \
		$(QEMUFLAGS)

.PHONY: run-uefi
run-uefi: edk2-ovmf-bins $(IMAGE_NAME).iso
	qemu-system-x86_64 \
		-cdrom $(IMAGE_NAME).iso \
		$(QEMUFLAGS) \
		$(QEMU_UEFI_FW)

.PHONY: run-hdd
run-hdd: $(IMAGE_NAME).hdd
	qemu-system-x86_64 \
		-hda $(IMAGE_NAME).hdd \
		$(QEMUFLAGS)

# Toolchain for building userspace StubidOS apps.
APP_CC := cc
APP_CFLAGS := -O2 -pipe -Wall -Wextra -std=gnu11 -nostdlib -ffreestanding -fno-pie -fno-pic -m64 -mno-red-zone -fno-stack-protector -mno-mmx -mno-sse -mno-sse2 -mno-80387
APP_LDFLAGS := -static -nostdlib

.PHONY: apps
apps:
	@mkdir -p preinstalled
	@mkdir -p preinstalled/bin/
	@rm -fr preinstalled/bin/*
	@found=0; for d in user/apps/*; do \
		[ -d "$$d" ] || continue; \
		name=$$(basename "$$d"); \
		ld="$$d/main.ld"; \
		src=""; \
		if [ -f "$$d/main.c" ]; then src="$$d/main.c"; \
		elif [ -f "$$d/main.S" ]; then src="$$d/main.S"; fi; \
		if [ -z "$$src" ] || [ ! -f "$$ld" ]; then \
			echo "skip $$name (need main.c+main.ld or main.S+main.ld)"; \
			continue; \
		fi; \
		echo "APP  $$name <- $$src"; \
		crt=""; if [ -f "$$d/main.c" ]; then crt="user/libs/crt0.c"; fi; \
		libsrc=""; for f in user/libs/*.c; do [ "$$f" = "user/libs/crt0.c" ] && continue; [ -f "$$f" ] && libsrc="$$libsrc $$f"; done; \
		$(APP_CC) $(APP_CFLAGS) -Iuser -Iuser/libs $$crt $$src $$libsrc -Wl,-T,$$ld $(APP_LDFLAGS) -o preinstalled/bin/$$name || exit 1; \
		found=1; \
	done; \
	if [ "$$found" -eq 0 ]; then echo "No apps found in user/apps/"; fi

.PHONY: preinstalled
preinstalled:
	@mkdir -p preinstalled
	@rm -fr preinstalled/*
	make apps
	cp ./LICENSE preinstalled/LICENSE

.PHONY: run-hdd-uefi
run-hdd-uefi: edk2-ovmf-bins $(IMAGE_NAME).hdd
	qemu-system-x86_64 \
		-hda $(IMAGE_NAME).hdd \
		$(QEMUFLAGS) \
		$(QEMU_UEFI_FW)

.INTERMEDIATE: edk2-ovmf-bins.tar.gz
edk2-ovmf-bins.tar.gz:
	curl -fL -o $@ https://github.com/osdev0/edk2-ovmf-stable-bins/releases/latest/download/edk2-ovmf-bins.tar.gz

edk2-ovmf-bins: edk2-ovmf-bins.tar.gz
	rm -rf edk2-ovmf-bins
	gunzip < edk2-ovmf-bins.tar.gz | tar -xf -

.INTERMEDIATE: limine-binary.tar.gz
limine-binary.tar.gz:
	curl -fL -o $@ https://github.com/Limine-Bootloader/Limine/releases/latest/download/limine-binary.tar.gz

# Date the source by the tarball, not the release inside it, so that what
# is made from it is remade whenever it is extracted. Not by the clock, as
# some touch use a finer one than file writes, dating it after what follows.
limine-binary/limine.c: limine-binary.tar.gz
	rm -rf limine-binary
	gunzip < limine-binary.tar.gz | tar -xf -
	touch -r limine-binary.tar.gz $@

# The utility depends on records of the variables it is built with, named
# after them, which are compared here and remade when they differ. They are
# made after extracting, which removes them.
override VARSFILES := $(addprefix limine-binary/,HOST_CC HOST_CFLAGS HOST_CPPFLAGS HOST_LDFLAGS HOST_LIBS)
override CHANGED_VARSFILES := $(foreach f,$(VARSFILES),$(shell test "x$$(cat $(f) 2>/dev/null)" = 'x$(subst ','\'',$($(notdir $(f))))' || echo $(f)))
.PHONY: FORCE
FORCE:
$(CHANGED_VARSFILES): FORCE
$(VARSFILES): limine-binary/limine.c
	@printf '%s\n' '$(subst ','\'',$($(notdir $@)))' > $@

# Remove the utility first, as its makefile does not track the toolchain.
limine-binary/limine: limine-binary/limine.c $(VARSFILES)
	rm -f $@
	$(MAKE) -C limine-binary \
		CC="$(HOST_CC)" \
		CFLAGS="$(HOST_CFLAGS)" \
		CPPFLAGS="$(HOST_CPPFLAGS)" \
		LDFLAGS="$(HOST_LDFLAGS)" \
		LIBS="$(HOST_LIBS)"

kernel/.deps-obtained:
	./kernel/get-deps

.PHONY: kernel
kernel: kernel/.deps-obtained
	$(MAKE) -C kernel

PREINSTALLED_FILES := $(shell find preinstalled -type f 2>/dev/null | sed 's/ /\\ /g')

$(IMAGE_NAME).iso: limine-binary/limine kernel $(PREINSTALLED_FILES)
	rm -rf iso_root
	mkdir -p iso_root/boot
	cp kernel/bin/installer iso_root/boot/installer
	mkdir -p iso_root/boot/limine
	cp limine.conf limine-binary/limine-bios.sys limine-binary/limine-bios-cd.bin limine-binary/limine-uefi-cd.bin iso_root/boot/limine/
	mkdir -p iso_root/EFI/BOOT
	cp limine-binary/BOOTX64.EFI iso_root/EFI/BOOT/
	cp limine-binary/BOOTIA32.EFI iso_root/EFI/BOOT/
	# Payload installed onto the target disk by the installer.
	mkdir -p iso_root/payload/boot/limine
	cp kernel/bin/kernel iso_root/payload/boot/kernel
	cp limine.disk.conf iso_root/payload/limine.conf
	cp limine-binary/limine-bios.sys iso_root/payload/boot/limine/limine-bios.sys
	mkdir -p preinstalled iso_root/payload/preinstalled
	cp -a preinstalled/. iso_root/payload/preinstalled/
	xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus \
		-apm-block-size 2048 --efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		iso_root -o $(IMAGE_NAME).iso
	./limine-binary/limine bios-install $(IMAGE_NAME).iso
	rm -rf iso_root

$(IMAGE_NAME).hdd: limine-binary/limine kernel
	rm -f $(IMAGE_NAME).hdd
	dd if=/dev/null bs=1024k seek=$(HDD_SIZE) of=$(IMAGE_NAME).hdd
	PATH=$$PATH:/usr/sbin:/sbin sgdisk $(IMAGE_NAME).hdd -n 1:$(HDD_PART_START):$(HDD_PART_END) -t 1:ef00 -m 1
	./limine-binary/limine bios-install $(IMAGE_NAME).hdd
	mformat -i $(IMAGE_NAME).hdd@@$(HDD_PART_OFFSET) -T $(HDD_PART_SECTORS) -h $(HDD_HEADS) -s $(HDD_SECTORS_PER_TRACK) ::
	mmd -i $(IMAGE_NAME).hdd@@$(HDD_PART_OFFSET) ::/EFI ::/EFI/BOOT ::/boot ::/boot/limine
	mcopy -i $(IMAGE_NAME).hdd@@$(HDD_PART_OFFSET) kernel/bin/kernel ::/boot
	mcopy -i $(IMAGE_NAME).hdd@@$(HDD_PART_OFFSET) limine.disk.conf ::/boot/limine/limine.conf
	mcopy -i $(IMAGE_NAME).hdd@@$(HDD_PART_OFFSET) limine-binary/limine-bios.sys ::/boot/limine
	mcopy -i $(IMAGE_NAME).hdd@@$(HDD_PART_OFFSET) limine-binary/BOOTX64.EFI ::/EFI/BOOT
	mcopy -i $(IMAGE_NAME).hdd@@$(HDD_PART_OFFSET) limine-binary/BOOTIA32.EFI ::/EFI/BOOT

.PHONY: clean
clean:
	$(MAKE) -C kernel clean
	rm -rf iso_root $(IMAGE_NAME).iso $(IMAGE_NAME).hdd

.PHONY: distclean
distclean: clean
	$(MAKE) -C kernel distclean
	rm -rf limine-binary limine-binary.tar.gz edk2-ovmf-bins edk2-ovmf-bins.tar.gz
