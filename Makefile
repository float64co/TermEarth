CFLAGS ?= -O2 -Wall -Wextra
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

.PHONY: all install uninstall clean

all: simearth

simearth: simearth.c
	$(CC) $(CFLAGS) -o $@ simearth.c -lncurses -lm

install: simearth
	install -d $(DESTDIR)$(BINDIR)
	install -m 755 simearth $(DESTDIR)$(BINDIR)/simearth

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/simearth

clean:
	rm -f simearth
