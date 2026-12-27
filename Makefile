CC      = gcc
PREFIX ?= /usr/local
VERSION ?= $(shell cat VERSION 2>/dev/null || echo 0.0.0)
# C11 dibutuhkan untuk _Thread_local: state runtime per-eksekusi harus
# terpisah antar coroutine/thread (lihat src/context.h).
CFLAGS  = -Wall -Wextra -std=c11 -g -pthread -DCPLUS_PREFIX=\"$(PREFIX)\" \
          -DCPLUS_VERSION=\"$(VERSION)\"
SRC     = src/token.c src/lexer.c src/parser.c src/env.c src/object.c src/eval.c src/bytecode.c src/compiler.c src/vm.c src/coroutine.c src/worker_pool.c src/async_io.c src/module.c src/package.c src/http.c src/datetime.c src/json.c src/dotenv.c src/shell.c src/net.c src/fs.c src/crypto.c src/uuid.c src/binary.c src/csv.c src/compression.c src/secret.c src/inquirer_native.c src/sqlite.c src/threading.c src/supervisor.c src/regexp.c src/process.c src/multiprocessing_native.c src/argparse.c src/error.c src/main.c src/sha256.c src/sysutil.c src/download.c src/version.c src/upgrade.c
CORE_SRC = $(filter-out src/main.c,$(SRC))
TARGET  = cplus
UPGRADE_UNIT = cplus-upgrade-unit
LDLIBS += -pthread

# Modul `http` butuh libcurl (paket libcurl-dev). Kalau tidak ada, C+ tetap
# bisa dibangun, hanya request http yang menampilkan error.
CURL_CFLAGS ?= $(shell pkg-config --cflags libcurl 2>/dev/null)
CURL_LIBS   ?= $(shell pkg-config --libs libcurl 2>/dev/null)
ifneq ($(strip $(CURL_LIBS)),)
CFLAGS += -DHAVE_CURL $(CURL_CFLAGS)
LDLIBS += $(CURL_LIBS)
endif

# Hash `crypto` memakai OpenSSL libcrypto bila tersedia. Tanpanya interpreter
# tetap dibangun; fungsi hash melaporkan bahwa dukungan hash tidak tersedia.
OPENSSL_CFLAGS ?= $(shell pkg-config --cflags libcrypto 2>/dev/null)
OPENSSL_LIBS   ?= $(shell pkg-config --libs libcrypto 2>/dev/null)
ifneq ($(strip $(OPENSSL_LIBS)),)
CFLAGS += -DHAVE_OPENSSL $(OPENSSL_CFLAGS)
LDLIBS += $(OPENSSL_LIBS)
endif

# TLS di modul `net` memakai OpenSSL libssl. Tanpanya interpreter tetap
# dibangun; net.tls_available() mengembalikan false dan fungsi TLS lain
# melaporkan bahwa dukungan TLS tidak tersedia.
SSL_CFLAGS ?= $(shell pkg-config --cflags libssl 2>/dev/null)
SSL_LIBS   ?= $(shell pkg-config --libs libssl 2>/dev/null)
ifneq ($(strip $(SSL_LIBS)),)
CFLAGS += -DHAVE_SSL $(SSL_CFLAGS)
LDLIBS += $(SSL_LIBS)
endif

# SQLite is loaded dynamically; Linux needs libdl, but not SQLite headers.
ifeq ($(shell uname -s 2>/dev/null),Linux)
LDLIBS += -ldl
endif

# Named POSIX semaphores (sem_open/close/unlink) are not provided by bionic.
# Termux exposes them via libandroid-posix-semaphore.
ifeq ($(shell uname -o 2>/dev/null),Android)
LDLIBS += -landroid-posix-semaphore
endif

# Modul `compression_native` memakai zlib bila tersedia. Tanpanya interpreter
# tetap dibangun; fungsi kompresi melaporkan bahwa zlib tidak tersedia.
ZLIB_CFLAGS ?= $(shell pkg-config --cflags zlib 2>/dev/null)
ZLIB_LIBS   ?= $(shell pkg-config --libs zlib 2>/dev/null)
ifneq ($(strip $(ZLIB_LIBS)),)
CFLAGS += -DHAVE_ZLIB $(ZLIB_CFLAGS)
LDLIBS += $(ZLIB_LIBS)
endif

BINDIR  = $(DESTDIR)$(PREFIX)/bin
LIBDIR  = $(DESTDIR)$(PREFIX)/share/cplus/lib

all: $(TARGET)

# PREFIX ikut dikompilasi ke binary, jadi bangun ulang kalau PREFIX berubah
.prefix: FORCE
	@echo '$(PREFIX)' | cmp -s - $@ || echo '$(PREFIX)' > $@

$(TARGET): $(SRC) .prefix
	$(CC) $(CFLAGS) $(SRC) -o $(TARGET) $(LDLIBS)

install: $(TARGET)
	install -d -m 755 $(BINDIR) $(LIBDIR)
	install -m 755 $(TARGET) "$(BINDIR)/.$(TARGET).tmp.$$$$" && \
		mv -f "$(BINDIR)/.$(TARGET).tmp.$$$$" "$(BINDIR)/$(TARGET)"
	@for f in lib/*.cp; do \
		base=$${f##*/}; \
		install -m 644 "$$f" "$(LIBDIR)/.$$base.tmp.$$$$" && \
			mv -f "$(LIBDIR)/.$$base.tmp.$$$$" "$(LIBDIR)/$$base" || exit 1; \
	done
	@echo "Terpasang: $(BINDIR)/$(TARGET)"
	@echo "Library  : $(LIBDIR)"
	@if [ -z "$(DESTDIR)" ] && [ -z "$$CPLUS_SUPPRESS_INSTALL_PATH_WARNING" ] && command -v cplus >/dev/null 2>&1; then \
		resolved=$$(command -v cplus); \
		target=$(BINDIR)/$(TARGET); \
		if [ "$$resolved" != "$$target" ] && [ "$$(readlink -f "$$resolved")" != "$$(readlink -f "$$target")" ]; then \
			echo "Peringatan: 'cplus' di PATH menunjuk ke $$resolved, bukan $$target."; \
			echo "            Jalankan 'hash -r' dan pastikan $(BINDIR) ada di depan PATH."; \
		fi; \
	fi

uninstall:
	rm -f $(BINDIR)/$(TARGET)
	rm -rf $(DESTDIR)$(PREFIX)/share/cplus

test: $(TARGET) cplus-coroutine-test $(UPGRADE_UNIT) $(BRIDGE_TEST)
	./$(UPGRADE_UNIT)
	CPLUS_CO_TEST=./cplus-coroutine-test sh tests/run.sh ./$(TARGET)
	python3 tests/vm_diff.py

# Benchmark AST baseline (Fase 0). `native` memakai modul json dan belum
# didukung spike VM; pakai `make bench-vm` untuk subset VM.
bench: $(TARGET)
	python3 tests/bench/run.py ./$(TARGET) --runs 5 --warmup 1

bench-vm: $(TARGET)
	python3 tests/bench/run.py ./$(TARGET) --vm --runs 5 --warmup 1 \
		--skip native

# Uji diferensial bahasa inti + Fase 2 (exception/with/native) AST vs --vm.
vm-phase2: $(TARGET) cplus-vm-bridge-test
	python3 tests/vm_diff.py
vm-phase1: vm-phase2
vm-phase0: vm-phase1

# Seperti vm-phase2 dengan ASan/UBSan/LSan. Leak AST pra-Fase 1 dimatikan
# khusus proses AST lewat VM_DIFF_AST_NO_LEAK; proses VM tetap diperiksa LSan.
vm-phase2-asan: cplus-asan cplus-asan-vm-bridge-test
	VM_DIFF_AST_NO_LEAK=1 ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
	LSAN_OPTIONS=print_suppressions=0:suppressions=tests/lsan.supp \
	CPLUS_VM_BRIDGE=./cplus-asan-vm-bridge-test \
		python3 tests/vm_diff.py ./cplus-asan
vm-phase1-asan: vm-phase2-asan

cplus-vm-bridge-test: tests/vm_bridge_harness.c $(CORE_SRC) .prefix
	$(CC) $(CFLAGS) -Isrc tests/vm_bridge_harness.c $(CORE_SRC) -o $@ $(LDLIBS)

cplus-asan-vm-bridge-test: tests/vm_bridge_harness.c $(CORE_SRC) .prefix
	$(CC) $(CFLAGS) -Isrc $(SAN_ASAN) tests/vm_bridge_harness.c $(CORE_SRC) -o $@ $(LDLIBS)

$(UPGRADE_UNIT): tests/upgrade_unit.c src/sha256.c src/version.c
	$(CC) $(CFLAGS) -Isrc tests/upgrade_unit.c src/sha256.c src/version.c -o $@

# --- Build sanitizer (B1) dan coroutine test harness (B5) -----------------
# Binary sengaja dibuat di root repo supaya <exedir>/lib tetap ditemukan,
# sama seperti ./cplus biasa.
SAN_ASAN  = -fsanitize=address,undefined -fno-omit-frame-pointer \
            -fno-sanitize-recover=undefined
SAN_UBSAN = -fsanitize=undefined -fno-omit-frame-pointer \
            -fno-sanitize-recover=undefined
SAN_TSAN  = -fsanitize=thread -fno-omit-frame-pointer

cplus-asan: $(SRC) .prefix
	$(CC) $(CFLAGS) $(SAN_ASAN) $(SRC) -o $@ $(LDLIBS)

cplus-coroutine-test: $(CORE_SRC) tests/coroutine_harness.c .prefix
	$(CC) $(CFLAGS) -Isrc -DCPLUS_TESTING $(CORE_SRC) tests/coroutine_harness.c -o $@ $(LDLIBS)

cplus-asan-coroutine-test: $(CORE_SRC) tests/coroutine_harness.c .prefix
	$(CC) $(CFLAGS) -Isrc -DCPLUS_TESTING $(SAN_ASAN) $(CORE_SRC) tests/coroutine_harness.c -o $@ $(LDLIBS)

cplus-ubsan-coroutine-test: $(CORE_SRC) tests/coroutine_harness.c .prefix
	$(CC) $(CFLAGS) -Isrc -DCPLUS_TESTING $(SAN_UBSAN) $(CORE_SRC) tests/coroutine_harness.c -o $@ $(LDLIBS)

cplus-tsan-coroutine-test: $(CORE_SRC) tests/coroutine_harness.c .prefix
	$(CC) $(CFLAGS) -Isrc -DCPLUS_TESTING $(SAN_TSAN) $(CORE_SRC) tests/coroutine_harness.c -o $@ $(LDLIBS)

cplus-ubsan: $(SRC) .prefix
	$(CC) $(CFLAGS) $(SAN_UBSAN) $(SRC) -o $@ $(LDLIBS)

cplus-tsan: $(SRC) .prefix
	$(CC) $(CFLAGS) $(SAN_TSAN) $(SRC) -o $@ $(LDLIBS)

cplus-asan-upgrade-unit: tests/upgrade_unit.c src/sha256.c src/version.c
	$(CC) $(CFLAGS) -Isrc $(SAN_ASAN) tests/upgrade_unit.c src/sha256.c src/version.c -o $@

# detect_leaks=0: AST modul/program memang hidup seumur proses. Kebocoran
# selain AST diperiksa terpisah oleh target `leaks` dengan suppressions.
asan: cplus-asan cplus-asan-coroutine-test cplus-asan-upgrade-unit
	ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
		./cplus-asan-upgrade-unit
	ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
		CPLUS_CO_TEST=./cplus-asan-coroutine-test sh tests/run.sh ./cplus-asan

# --- Kebocoran memori (batch B3) ------------------------------------------
# Satu-satunya alokasi yang boleh hidup seumur proses adalah AST parser
# (lihat tests/lsan.supp). Env, Value, string, dan collection harus nol bocor.
LSAN_ENV = ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
           LSAN_OPTIONS=suppressions=tests/lsan.supp

leaks: cplus-asan cplus-asan-coroutine-test
	$(LSAN_ENV) ./cplus-asan tests/stress.cp
	$(LSAN_ENV) ./cplus-asan tests/leaks.cp
	$(LSAN_ENV) ./cplus-asan tests/multiprocessing.cp
	$(LSAN_ENV) ./cplus-asan-coroutine-test tests/coroutines.cp
	@echo "leaks: bersih"

ubsan: cplus-ubsan cplus-ubsan-coroutine-test
	UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
		CPLUS_CO_TEST=./cplus-ubsan-coroutine-test sh tests/run.sh ./cplus-ubsan

# Jalankan scheduler stress test di TSan setelah coroutine tersedia.
tsan: cplus-tsan-coroutine-test
	TSAN_OPTIONS=halt_on_error=1 ./cplus-tsan-coroutine-test tests/coroutines.cp

clean:
	rm -f $(TARGET) cplus-asan cplus-ubsan cplus-tsan cplus-coroutine-test \
		cplus-asan-coroutine-test cplus-ubsan-coroutine-test cplus-tsan-coroutine-test \
		cplus-vm-bridge-test cplus-asan-vm-bridge-test \
		$(UPGRADE_UNIT) cplus-asan-upgrade-unit .prefix

FORCE:
.PHONY: all install test bench bench-vm vm-phase0 vm-phase1 vm-phase1-asan vm-phase2 vm-phase2-asan asan leaks ubsan tsan clean FORCE
