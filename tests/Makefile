# SPDX-License-Identifier: EUPL-1.2
CC ?= cc
OBJCOPY ?= objcopy
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -D_DEFAULT_SOURCE
SOLAROS_FIRMWARE_PROJECT_DIR ?= ../../solar_os
FW_INCLUDE := $(SOLAROS_FIRMWARE_PROJECT_DIR)/include
SRC := ../src
CORE := ../vendor/volvelle/host/core
HOSTDIR := ../vendor/volvelle/host
TESTS := hal_test grammar_test plumb_test fs_test env_test app_test

.PHONY: all test clean

all: $(TESTS)

hal_test: hal_test.c $(SRC)/volvelle_hal.c $(SRC)/volvelle_hal.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_hal.c -o $@

grammar_test: grammar_test.c $(SRC)/volvelle_shared.c $(SRC)/volvelle_solaros.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_shared.c -o $@

plumb_test: plumb_test.c $(SRC)/volvelle_plumb.c $(SRC)/volvelle_plumb.h $(SRC)/volvelle_shared.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_plumb.c ../src/volvelle_shared.c -o $@

fs_test: fs_test.c $(SRC)/volvelle_fs.c $(SRC)/volvelle_fs.h $(SRC)/volvelle_shared.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_fs.c ../src/volvelle_shared.c -o $@

test: clean all
	./hal_test
	./grammar_test
	./plumb_test
	./fs_test
	./env_test
	./app_test

clean:
	rm -f $(TESTS) $(TESTS:=.*.o) $(TESTS:=.o)

app_test: app_test.c $(SRC)/volvelle_app.c $(SRC)/volvelle_fs.c $(SRC)/volvelle_hal.c $(SRC)/volvelle_plumb.c $(SRC)/volvelle_shared.c $(SRC)/volvelle_screen.c $(SRC)/volvelle_env.c $(HOSTDIR)/status_vm.c $(CORE)/uxn2_core.c
	$(CC) $(CPPFLAGS) -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -I$(HOSTDIR) -std=c11 -O2 -Wall -Wextra -Werror -D_DEFAULT_SOURCE -c $< -o $@.test.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_fs.c -o $@.fs.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_hal.c -o $@.hal.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_plumb.c -o $@.plumb.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_shared.c -o $@.shared.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_env.c -o $@.env.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -c $(SRC)/volvelle_screen.c -o $@.screen.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -DVOLVELLE_NO_AUDIO -c $(CORE)/uxn2_core.c -o $@.core.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -DVOLVELLE_INSTANCE_PREFIX=st_ -DVOLVELLE_NO_AUDIO -Dscreen_wmar2=st_screen_wmar2 -Dscreen_hmar2=st_screen_hmar2 -Ddatetime_seconds=st_datetime_seconds -w -c $(CORE)/uxn2_core.c -o $@.core-st.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -DVOLVELLE_INSTANCE_PREFIX=st_ -DVOLVELLE_NO_AUDIO -w -c $(HOSTDIR)/status_vm.c -o $@.statusvm.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -D_DEFAULT_SOURCE -w -c $(HOSTDIR)/rom_meta.c -o $@.meta.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -D_DEFAULT_SOURCE -w -c $(HOSTDIR)/context.c -o $@.context.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -DVOLVELLE_INSTANCE_PREFIX=st_ -DVOLVELLE_NO_AUDIO -Dscreen_wmar2=st_screen_wmar2 -Dscreen_hmar2=st_screen_hmar2 -Ddatetime_seconds=st_datetime_seconds -w -c $(SRC)/volvelle_strip.c -o $@.strip.o
	$(CC) $@.test.o $@.fs.o $@.hal.o $@.plumb.o $@.shared.o $@.screen.o $@.statusvm.o $@.core.o $@.core-st.o $@.meta.o $@.context.o $@.strip.o $@.env.o -o $@

env_test: env_test.c $(SRC)/volvelle_env.c $(SRC)/volvelle_env.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_env.c -o $@
