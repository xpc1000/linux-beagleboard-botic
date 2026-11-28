# SPDX-License-Identifier: GPL-2.0
#
# Out-of-tree build of the Botic 7 ALSA driver for BeagleBone Black.
#
#   make                 build all modules against the running kernel
#   make install         install modules into /lib/modules/$(KVER)/updates
#   make dtbo            build the device tree overlays
#   make dtbo_install    copy overlays to /boot/dtbs/$(KVER)/overlays
#
# Cross build: make KVER=<version> KDIR=<kernel build dir> ARCH=arm \
#              CROSS_COMPILE=arm-linux-gnueabihf-

ifneq ($(KERNELRELEASE),)
# ---- Kbuild part -------------------------------------------------------
obj-m += snd-soc-botic.o
obj-m += snd-soc-botic-codec.o
obj-m += snd-soc-sabre32.o
obj-m += snd-soc-davinci-mcasp.o
obj-m += snd-soc-ti-edma.o

snd-soc-botic-y         := src/botic-card.o
snd-soc-botic-codec-y   := src/botic-codec.o
snd-soc-sabre32-y       := src/sabre32.o
snd-soc-davinci-mcasp-y := mcasp/gen/davinci-mcasp.o
snd-soc-ti-edma-y       := mcasp/gen/edma-pcm.o

ccflags-y += -I$(src)/src

else
# ---- normal make part --------------------------------------------------
KVER  ?= $(shell uname -r)
KDIR  ?= /lib/modules/$(KVER)/build
PWD   := $(shell pwd)
DTC   ?= dtc
DTBO_DIR ?= /boot/dtbs/$(KVER)/overlays

OVERLAYS := dts/BOTIC-SABRE32-00A0.dtbo dts/BOTIC-00A0.dtbo

all: mcasp/gen/davinci-mcasp.c
	$(MAKE) -C $(KDIR) M=$(PWD) modules

# Patched McASP driver matching the target kernel
mcasp/gen/davinci-mcasp.c:
	./mcasp/fetch.sh $(KVER)

install: all
	$(MAKE) -C $(KDIR) M=$(PWD) INSTALL_MOD_DIR=updates modules_install
	depmod -a $(KVER)

# Overlays: preprocess with the kernel's dt-bindings headers
DT_INC ?= $(firstword $(wildcard $(KDIR)/include /usr/src/linux-headers-$(KVER)/include))

dts/%.dtbo: dts/%.dtso
	cpp -nostdinc -undef -D__DTS__ -x assembler-with-cpp -I $(DT_INC) $< -o $@.tmp
	$(DTC) -@ -I dts -O dtb -o $@ $@.tmp
	rm -f $@.tmp

dtbo: $(OVERLAYS)

dtbo_install: dtbo
	install -d $(DTBO_DIR)
	install -m 0644 $(OVERLAYS) $(DTBO_DIR)/

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
	rm -f dts/*.dtbo dts/*.tmp

distclean: clean
	rm -rf mcasp/gen mcasp/orig

.PHONY: all install dtbo dtbo_install clean distclean
endif
