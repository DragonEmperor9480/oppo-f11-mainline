obj-m := mtk_ccci_6771.o
mtk_ccci_6771-objs := mtk_ccci_core.o mtk_ccci_ccif.o mtk_ccci_char.o mtk_ccci_rpc.o mtk_ccci_cldma.o

LINUX_SRC ?= /run/media/shura/sata_ssd/spartan-linux/linux-mt6771
KDIR ?= /run/media/shura/sata_ssd/Projects/oppo-f11/mainline-port/sleep-camera/out-oppo
PWD := $(shell pwd)

all:
	$(MAKE) -C $(LINUX_SRC) O=$(KDIR) M=$(PWD) ARCH=arm64 LLVM=1 KBUILD_MODPOST_WARN=1 modules

clean:
	$(MAKE) -C $(LINUX_SRC) O=$(KDIR) M=$(PWD) ARCH=arm64 LLVM=1 clean
