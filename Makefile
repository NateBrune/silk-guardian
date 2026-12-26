obj-m += silk.o

KERNELVER	?= $(shell uname -r)
KERNELDIR	?= /lib/modules/$(KERNELVER)/build
PWD		:= $(shell pwd)

all:
	make -C $(KERNELDIR) M=$(PWD)

clean:
	make -C $(KERNELDIR) M=$(PWD) clean

install:
	make -C $(KERNELDIR) M=$(PWD) modules_install
	/sbin/depmod -a $(KERNELVER)

# Userspace tests for the Thunderbolt uevent filter and the monitor's
# liveness/self-exit logic: no kernel build and no hardware needed (see
# tests/ and THUNDERBOLT-DETECTION.md section 6).
test:
	sh tests/run_uevent_parse.sh
	sh tests/run_liveness.sh

monitor: silk-tb-monitor.c silk-tb-monitor.h
	$(CC) -Wall -Wextra -Werror -O2 -o silk-tb-monitor silk-tb-monitor.c

install-monitor: monitor
	install -Dm0755 silk-tb-monitor /usr/local/sbin/silk-tb-monitor
	install -Dm0644 silk-tb-monitor.service /etc/systemd/system/silk-tb-monitor.service
	systemctl daemon-reload
