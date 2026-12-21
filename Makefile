# yadwde: the yadwOS desktop (X11 window manager + top bar + dock + launcher)
CC     ?= cc
PREFIX ?= /usr/local
CFLAGS += -O2 -Wall -Wextra `pkg-config --cflags xft x11`
LIBS    = `pkg-config --libs xft x11`

yadwde: yadwde.c
	$(CC) $(CFLAGS) -o $@ yadwde.c $(LIBS)

install: yadwde
	install -m 755 yadwde $(DESTDIR)$(PREFIX)/bin/yadwde

clean:
	rm -f yadwde

.PHONY: install clean
