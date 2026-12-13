# Same sources, two kernels.
#   QNX   (default): scripts/build.sh          -> build/aarch64le       (qcc in the qnx800 image)
#   Linux:           scripts/build-linux.sh    -> build/linux-aarch64   (gcc, Debian bookworm arm64)
# Host unit tests:   make test-host
# Everything OS-specific is in src/os_$(OS).c, src/i2c_bus_$(OS).c and src/loopd_$(OS).c.

OS ?= qnx

ifeq ($(OS),qnx)
CC      := qcc
TARGET  := -Vgcc_ntoaarch64le
OUT     := build/aarch64le
OSFLAGS :=
LIBS    := -lm
else ifeq ($(OS),linux)
CC      := $(or $(LINUX_CC),gcc)
TARGET  :=
OUT     := build/linux-aarch64
OSFLAGS := -D_GNU_SOURCE -pthread
LIBS    := -lm -lrt
else
$(error OS must be qnx or linux)
endif

CFLAGS  := $(TARGET) -std=gnu11 -O2 -g -Wall -Wextra -Werror -Iinclude $(OSFLAGS)
LDFLAGS := $(TARGET) $(OSFLAGS)

PROGS   := control_loop watchdog jointd jointd_test jointcal loopd loopctl loopd_probe ai_advisor fault_injector ulstat ulreport i2c_traffic jointrec staleprobe i2c_recover
OSSRC   := src/os_$(OS).c
COMMON  := src/ul_shm.c src/ul_rt.c src/rp1_gpio.c $(OSSRC)
I2C     := src/i2c_bus.c src/i2c_bus_$(OS).c
JOINT   := src/joint_hw.c src/joint_conv.c $(I2C)

all: $(addprefix $(OUT)/,$(PROGS))

$(OUT)/control_loop:   src/control_loop.c src/loop_logic.c $(COMMON) include/*.h
$(OUT)/watchdog:       src/watchdog.c $(COMMON) include/*.h
$(OUT)/jointd:         src/jointd.c src/angle_check.c src/fake_servo.c $(JOINT) $(COMMON) include/*.h
# The test build: the same source plus the fault campaign's hook (SIGUSR1: implausible angle).
$(OUT)/jointd_test:    src/jointd.c src/angle_check.c src/fake_servo.c $(JOINT) $(COMMON) include/*.h
$(OUT)/jointd_test:    CFLAGS += -DUL_TEST_HOOKS
$(OUT)/jointcal:       src/jointcal.c $(JOINT) $(COMMON) include/*.h
$(OUT)/loopd:          src/loopd_$(OS).c src/loopd_core.c src/loopd_advise.c src/ul_status.c $(COMMON) include/*.h
$(OUT)/loopctl:        src/loopctl.c $(OSSRC) include/*.h
$(OUT)/loopd_probe:    src/loopd_probe.c $(OSSRC) include/*.h
$(OUT)/ai_advisor:     src/ai_advisor.c src/advisor_model.c src/sandbox_probe.c src/ul_status.c $(COMMON) include/*.h
$(OUT)/fault_injector: src/fault_injector.c src/ul_status.c $(COMMON) include/*.h
$(OUT)/ulstat:         src/ulstat.c src/ul_status.c src/ul_shm.c include/*.h
$(OUT)/ulreport:       src/ulreport.c src/ul_status.c src/ul_shm.c include/*.h
$(OUT)/i2c_traffic:    src/i2c_traffic.c $(I2C) src/ul_shm.c include/*.h
$(OUT)/jointrec:       src/jointrec.c src/ul_shm.c include/*.h
$(OUT)/staleprobe:     src/staleprobe.c $(COMMON) include/*.h
$(OUT)/i2c_recover:    src/i2c_recover_main.c src/i2c_recover.c $(COMMON) include/*.h

$(OUT)/%:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^) $(LDFLAGS) $(LIBS)

test-host:
	@mkdir -p build/host
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_loop_logic tests/test_loop_logic.c src/loop_logic.c
	./build/host/test_loop_logic
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_angle_check tests/test_angle_check.c src/angle_check.c
	./build/host/test_angle_check
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_joint_conv tests/test_joint_conv.c src/joint_conv.c
	./build/host/test_joint_conv
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_advisor_model tests/test_advisor_model.c src/advisor_model.c -lm
	./build/host/test_advisor_model
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_loopd_advise tests/test_loopd_advise.c src/loopd_advise.c -lm
	./build/host/test_loopd_advise
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_fake_servo tests/test_fake_servo.c src/fake_servo.c -lm
	./build/host/test_fake_servo
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_sample_read tests/test_sample_read.c src/ul_shm.c
	./build/host/test_sample_read
	cc -std=c11 -Wall -Wextra -Werror -Iinclude -o build/host/test_i2c_recover tests/test_i2c_recover.c src/i2c_recover.c
	./build/host/test_i2c_recover
	python3 tools/angle_replay.py > build/host/angle_replay.txt && tail -1 build/host/angle_replay.txt
	sh tests/check_loop_rules.sh
	python3 tools/claims.py

clean:
	rm -rf build

.PHONY: all test-host clean
