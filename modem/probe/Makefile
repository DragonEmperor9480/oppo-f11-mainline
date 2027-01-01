obj-m := md6771_probe.o

LINUX_SRC ?= /run/media/shura/sata_ssd/spartan-linux/linux-mt6771
KDIR ?= /run/media/shura/sata_ssd/Projects/oppo-f11/mainline-port/sleep-camera/out-oppo
PWD := $(shell pwd)

all:
	$(MAKE) -C $(LINUX_SRC) O=$(KDIR) M=$(PWD) ARCH=arm64 LLVM=1 modules

clean:
	$(MAKE) -C $(LINUX_SRC) O=$(KDIR) M=$(PWD) ARCH=arm64 LLVM=1 clean
