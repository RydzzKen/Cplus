CC      = gcc
PREFIX ?= /usr/local
# C11 dibutuhkan untuk _Thread_local: state runtime per-eksekusi harus
# terpisah antar coroutine/thread (lihat src/context.h).
CFLAGS  = -Wall -Wextra -std=c11 -g -pthread -DCPLUS_PREFIX=\"$(PREFIX)\"
SRC     = src/token.c src/lexer.c src/parser.c src/env.c src/eval.c src/coroutine.c src/worker_pool.c src/async_io.c src/module.c src/package.c src/http.c src/datetime.c src/json.c src/dotenv.c src/shell.c src/net.c src/fs.c src/crypto.c src/secret.c src/sqlite.c src/threading.c src/error.c src/main.c
CORE_SRC = $(filter-out src/main.c,$(SRC))
TARGET  = cplus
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

# SQLite is loaded dynamically; Linux needs libdl, but not SQLite headers.
ifeq ($(shell uname -s 2>/dev/null),Linux)
LDLIBS += -ldl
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
	install -d $(BINDIR) $(LIBDIR)
	install -m 755 $(TARGET) $(BINDIR)/$(TARGET)
	install -m 644 lib/*.cp $(LIBDIR)/
	@echo "Terpasang: $(BINDIR)/$(TARGET)"
	@echo "Library  : $(LIBDIR)"

uninstall:
	rm -f $(BINDIR)/$(TARGET)
	rm -rf $(DESTDIR)$(PREFIX)/share/cplus

test: $(TARGET) cplus-coroutine-test
	CPLUS_CO_TEST=./cplus-coroutine-test sh tests/run.sh ./$(TARGET)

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

# detect_leaks=0: AST modul/program memang hidup seumur proses. Kebocoran
# selain AST diperiksa terpisah oleh target `leaks` dengan suppressions.
asan: cplus-asan cplus-asan-coroutine-test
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
		cplus-asan-coroutine-test cplus-ubsan-coroutine-test cplus-tsan-coroutine-test .prefix

FORCE:
.PHONY: all install uninstall test asan leaks ubsan tsan clean FORCE
