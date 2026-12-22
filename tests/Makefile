# SPDX-License-Identifier: EUPL-1.2
CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror
SOLAROS_FIRMWARE_PROJECT_DIR ?= ../../solar_os
FW_INCLUDE := $(SOLAROS_FIRMWARE_PROJECT_DIR)/include
SRC := ../src
TESTS := hal_test grammar_test plumb_test fs_test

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

test: all
	./hal_test
	./grammar_test
	./plumb_test
	./fs_test

clean:
	rm -f $(TESTS)
