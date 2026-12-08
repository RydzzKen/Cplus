CC      = gcc
PREFIX ?= /usr/local
CFLAGS  = -Wall -Wextra -std=c99 -g -DCPLUS_PREFIX=\"$(PREFIX)\"
SRC     = src/token.c src/lexer.c src/parser.c src/env.c src/eval.c src/module.c src/package.c src/http.c src/datetime.c src/json.c src/dotenv.c src/shell.c src/net.c src/fs.c src/crypto.c src/sqlite.c src/error.c src/main.c
TARGET  = cplus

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

test: $(TARGET)
	sh tests/run.sh ./$(TARGET)

clean:
	rm -f $(TARGET) .prefix

FORCE:
.PHONY: all install uninstall test clean FORCE
