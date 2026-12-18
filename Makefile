CFLAGS ?= -O2 -Wall -Wextra
simearth: simearth.c
	$(CC) $(CFLAGS) -o $@ simearth.c -lncurses -lm
clean:
	rm -f simearth
