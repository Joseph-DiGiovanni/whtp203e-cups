# Westinghouse WHTP203e CUPS driver
PREFIX    ?= /usr
DESTDIR   ?=
CC        ?= cc
PKG_CONFIG ?= pkg-config

SERVERBIN := $(or $(shell $(PKG_CONFIG) --variable=cups_serverbin cups 2>/dev/null),/usr/lib/cups)
DATADIR   := $(or $(shell $(PKG_CONFIG) --variable=cups_datadir cups 2>/dev/null),/usr/share/cups)
ifneq ($(PREFIX),/usr)
SERVERBIN := $(PREFIX)/lib/cups
DATADIR   := $(PREFIX)/share/cups
endif

CFLAGS  ?= -O2
override CFLAGS += -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wno-deprecated-declarations \
           $(shell $(PKG_CONFIG) --cflags cups 2>/dev/null)
LDLIBS  += $(or $(shell $(PKG_CONFIG) --libs cups 2>/dev/null),-lcups) -lcupsimage

FILTER := rastertowhtspl
PPD    := ppd/Westinghouse-WHTP203e.ppd
QUIRKS := usb-quirks/whtp203e

.PHONY: all check install uninstall clean

all: $(FILTER)

$(FILTER): src/rastertowhtspl.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(LDLIBS)

check: $(FILTER)
	python3 tests/run_vectors.py --filter ./$(FILTER) --ppd $(PPD) --vectors tests/vectors
	python3 tests/run_status.py --filter ./$(FILTER) --ppd $(PPD) --vectors tests/vectors

install: $(FILTER)
	install -Dm755 $(FILTER) $(DESTDIR)$(SERVERBIN)/filter/$(FILTER)
	install -Dm644 $(PPD) $(DESTDIR)$(DATADIR)/model/westinghouse/Westinghouse-WHTP203e.ppd
	install -Dm644 $(QUIRKS) $(DESTDIR)$(DATADIR)/usb/whtp203e

uninstall:
	rm -f $(DESTDIR)$(SERVERBIN)/filter/$(FILTER) \
	      $(DESTDIR)$(DATADIR)/model/westinghouse/Westinghouse-WHTP203e.ppd \
	      $(DESTDIR)$(DATADIR)/usb/whtp203e
	-rmdir $(DESTDIR)$(DATADIR)/model/westinghouse 2>/dev/null

clean:
	rm -f $(FILTER)
