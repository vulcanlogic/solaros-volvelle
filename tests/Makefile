# SPDX-License-Identifier: EUPL-1.2
CC ?= cc
CXX ?= $(CC)
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -D_DEFAULT_SOURCE
SOLAROS_FIRMWARE_PROJECT_DIR ?= ../../solar_os
O := .
FW_INCLUDE := $(SOLAROS_FIRMWARE_PROJECT_DIR)/include
SOLAROS_RETICULUM_DIR ?= ../../solaros-reticulum
SRC := ../src
HOSTDIR := ../vendor/volvelle/host
CORE := ../vendor/volvelle/host/core
CRYPTO := ../vendor/volvelle/crypto
CRYPTO_OBJECTS_SUFFIXES := crypto-base crypto-hash crypto-gcm crypto-ghash crypto-gf128 crypto-aesc crypto-aes1 crypto-aes2 crypto-aes3 crypto-bc crypto-ac crypto-sha crypto-hkdf crypto-rng crypto-ed crypto-sha5 crypto-bn crypto-chacha crypto-chachap crypto-poly crypto-cipher crypto-curve
TESTS := hal_test grammar_test plumb_test fs_test env_test spool_router_test audio_test app_test
PATCH := ../patches/factotum-solaros.patch

.PHONY: all test clean

all: $(TESTS)

hal_test: hal_test.c $(SRC)/volvelle_hal.c $(SRC)/volvelle_hal.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_hal.c -o $@

grammar_test: grammar_test.c $(SRC)/volvelle_shared.c $(SRC)/volvelle_compat.c $(SRC)/volvelle_solaros.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_shared.c ../src/volvelle_compat.c -o $@

plumb_test: plumb_test.c $(SRC)/volvelle_plumb.c $(SRC)/volvelle_plumb.h $(SRC)/volvelle_shared.c $(SRC)/volvelle_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_plumb.c ../src/volvelle_shared.c ../src/volvelle_compat.c -o $@

fs_test: fs_test.c $(SRC)/volvelle_fs.c $(SRC)/volvelle_fs.h $(SRC)/volvelle_shared.c $(SRC)/volvelle_compat.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_fs.c ../src/volvelle_shared.c ../src/volvelle_compat.c -o $@

env_test: env_test.c $(SRC)/volvelle_env.c $(SRC)/volvelle_env.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_env.c -o $@

spool_router_test: spool_router_test.c $(SRC)/volvelle_spool.c $(SRC)/volvelle_fs.c $(SRC)/volvelle_shared.c $(SRC)/volvelle_compat.c stub_job_host.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(SRC) -I$(SOLAROS_RETICULUM_DIR)/include -idirafter "$(FW_INCLUDE)" $< ../src/volvelle_fs.c ../src/volvelle_shared.c ../src/volvelle_spool.c ../src/volvelle_compat.c stub_job_host.c -o $@

$(O)/vendor/volvelle/host/factotum.cpp: ../vendor/volvelle/host/factotum.cpp ../vendor/volvelle/host/factotum.h $(PATCH)
	@mkdir -p $(O)/vendor/volvelle/host
	cp ../vendor/volvelle/host/factotum.cpp ../vendor/volvelle/host/factotum.h $(O)/vendor/volvelle/host/
	cd $(O)/vendor && patch -p2 < ../../patches/factotum-solaros.patch

app_test: app_test.c $(O)/vendor/volvelle/host/factotum.cpp $(SRC)/volvelle_app.c $(SRC)/volvelle_fs.c $(SRC)/volvelle_hal.c $(SRC)/volvelle_plumb.c $(SRC)/volvelle_shared.c $(SRC)/volvelle_screen.c $(SRC)/volvelle_env.c $(HOSTDIR)/status_vm.c $(HOSTDIR)/rom_meta.c $(HOSTDIR)/context.c $(CORE)/uxn2_core.c
	$(CC) $(CPPFLAGS) -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -I$(HOSTDIR) -std=c11 -O2 -Wall -Wextra -Werror -D_DEFAULT_SOURCE -c $< -o $@.test.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_fs.c -o $@.fs.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_hal.c -o $@.hal.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_plumb.c -o $@.plumb.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_shared.c -o $@.shared.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_compat.c -o $@.compat.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_screen.c -o $@.screen.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(SRC)/volvelle_env.c -o $@.env.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -DVOLVELLE_NO_AUDIO -c $(CORE)/uxn2_core.c -o $@.core.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -DVOLVELLE_INSTANCE_PREFIX=st_ -DVOLVELLE_NO_AUDIO -Dscreen_wmar2=st_screen_wmar2 -Dscreen_hmar2=st_screen_hmar2 -Ddatetime_seconds=st_datetime_seconds -w -c $(CORE)/uxn2_core.c -o $@.core-st.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -DVOLVELLE_INSTANCE_PREFIX=st_ -DVOLVELLE_NO_AUDIO -w -c $(HOSTDIR)/status_vm.c -o $@.statusvm.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -D_DEFAULT_SOURCE -w -c $(HOSTDIR)/rom_meta.c -o $@.meta.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(HOSTDIR) -I$(CORE) -idirafter "$(FW_INCLUDE)" -D_DEFAULT_SOURCE -w -c $(HOSTDIR)/context.c -o $@.context.o
	$(CC) -std=c11 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -DVOLVELLE_INSTANCE_PREFIX=st_ -DVOLVELLE_NO_AUDIO -Dscreen_wmar2=st_screen_wmar2 -Dscreen_hmar2=st_screen_hmar2 -Ddatetime_seconds=st_datetime_seconds -w -c $(SRC)/volvelle_strip.c -o $@.strip.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(O)/vendor/volvelle/host -I$(HOSTDIR) -I$(CORE) -I$(CRYPTO) -idirafter "$(FW_INCLUDE)" -w -c $(O)/vendor/volvelle/host/factotum.cpp -o $@.factotum.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/Crypto.cpp -o $@.crypto-base.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/Hash.cpp -o $@.crypto-hash.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/GCM.cpp -o $@.crypto-gcm.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/GHASH.cpp -o $@.crypto-ghash.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/GF128.cpp -o $@.crypto-gf128.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/AESCommon.cpp -o $@.crypto-aesc.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/AES128.cpp -o $@.crypto-aes1.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/AES256.cpp -o $@.crypto-aes2.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/AES192.cpp -o $@.crypto-aes3.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/BlockCipher.cpp -o $@.crypto-bc.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/AuthenticatedCipher.cpp -o $@.crypto-ac.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/SHA256.cpp -o $@.crypto-sha.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/HKDF.cpp -o $@.crypto-hkdf.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/RNG.cpp -o $@.crypto-rng.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/Ed25519.cpp -o $@.crypto-ed.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/SHA512.cpp -o $@.crypto-sha5.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/BigNumberUtil.cpp -o $@.crypto-bn.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/ChaCha.cpp -o $@.crypto-chacha.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/ChaChaPoly.cpp -o $@.crypto-chachap.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/Poly1305.cpp -o $@.crypto-poly.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/Cipher.cpp -o $@.crypto-cipher.o
	$(CXX) -std=c++17 -O2 -I$(SRC) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w -c $(CRYPTO)/Curve25519.cpp -o $@.crypto-curve.o
		$(CXX) $@.test.o $@.fs.o $@.hal.o $@.plumb.o $@.shared.o $@.compat.o $@.screen.o $@.statusvm.o $@.core.o $@.core-st.o $@.meta.o $@.context.o $@.strip.o $@.env.o $@.factotum.o $(addsuffix .o,$(addprefix $@.,$(CRYPTO_OBJECTS_SUFFIXES))) -o $@ -lm

test: clean all
	./hal_test
	./grammar_test
	./plumb_test
	./fs_test
	./env_test
	./spool_router_test
	./audio_test
	./app_test

clean:
	rm -f $(TESTS) $(TESTS:=.*.o) $(TESTS:=.o)

stub_job_host.c:
	@echo '#include "solar_os_native_job_abi.h"' > $@
	@echo 'const solar_os_native_job_host_api_v1_t *solar_os_native_job_host_v1(void){return 0;}' >> $@

audio_test: audio_test.c platform_posix.c $(CORE)/uxn2_core.c $(CORE)/uxn2_core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(CORE) -idirafter "$(FW_INCLUDE)" -w $< platform_posix.c -o $@
