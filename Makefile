CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

.PHONY: all install uninstall clean

all: termearth

termearth: termearth.c
	$(CC) $(CFLAGS) -o $@ termearth.c -lncurses -lm

install: termearth
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 termearth $(DESTDIR)$(BINDIR)/termearth

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/termearth

clean:
	rm -f termearth simearth
