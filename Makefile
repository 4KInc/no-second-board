# Cross-build for the Raspberry Pi 5 (QNX SDP 8.0, aarch64le) inside the qnx800
# Docker container:  scripts/build.sh   (or `make` with qnxsdp-env.sh sourced)
# Host unit tests:   make test-host

CC      := qcc
TARGET  := -Vgcc_ntoaarch64le
CFLAGS  := $(TARGET) -std=gnu11 -O2 -g -Wall -Wextra -Werror -Iinclude
LDFLAGS := $(TARGET)
OUT     := build/aarch64le

PROGS   := control_loop watchdog jointd jointcal loopd fault_injector ulstat i2c_traffic
COMMON  := src/ul_shm.c src/ul_rt.c src/rp1_gpio.c

all: $(addprefix $(OUT)/,$(PROGS))

$(OUT)/control_loop: src/control_loop.c src/loop_logic.c $(COMMON) include/*.h
$(OUT)/watchdog:     src/watchdog.c $(COMMON) include/*.h
$(OUT)/jointd:       src/jointd.c src/joint_hw.c src/joint_conv.c src/i2c_bus.c $(COMMON) include/*.h
$(OUT)/jointcal:     src/jointcal.c src/joint_hw.c src/joint_conv.c src/i2c_bus.c $(COMMON) include/*.h
$(OUT)/loopd:        src/loopd.c src/ul_status.c $(COMMON) include/*.h
$(OUT)/fault_injector: src/fault_injector.c src/ul_status.c $(COMMON) include/*.h
$(OUT)/ulstat:       src/ulstat.c src/ul_status.c src/ul_shm.c include/*.h
$(OUT)/i2c_traffic:  src/i2c_traffic.c src/i2c_bus.c src/ul_shm.c include/*.h

$(OUT)/%:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^) $(LDFLAGS) -lm

test-host:
	@mkdir -p build/host
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_loop_logic tests/test_loop_logic.c src/loop_logic.c
	./build/host/test_loop_logic
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_joint_conv tests/test_joint_conv.c src/joint_conv.c
	./build/host/test_joint_conv
	sh tests/check_loop_rules.sh

clean:
	rm -rf build

.PHONY: all test-host clean
