obj-m += lab4_workqueue.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

load:
	sudo insmod lab4_workqueue.ko

unload:
	sudo rmmod lab4_workqueue

status:
	cat /proc/tsulab

log:
	sudo dmesg | tail -50
