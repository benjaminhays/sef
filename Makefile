# sef - look up Jewish texts from the command line
# See LICENSE file for copyright and license details.
.POSIX:

include config.mk

all: sef

config.h:
	cp config.def.h $@

sef.o: sef.c config.h config.mk
	$(CC) $(CPPFLAGS) $(CFLAGS) -c sef.c

sef: sef.o
	$(CC) $(LDFLAGS) -o $@ sef.o $(LDLIBS)

clean:
	rm -f sef sef.o sef-$(VERSION).tar.gz

dist: clean
	mkdir -p sef-$(VERSION)
	cp LICENSE Makefile README config.def.h config.mk sef.1 sef.c sef-$(VERSION)
	tar -czf sef-$(VERSION).tar.gz sef-$(VERSION)
	rm -rf sef-$(VERSION)

install: all
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp -f sef $(DESTDIR)$(PREFIX)/bin
	chmod 755 $(DESTDIR)$(PREFIX)/bin/sef
	mkdir -p $(DESTDIR)$(MANPREFIX)/man1
	sed "s/VERSION/$(VERSION)/g" < sef.1 > $(DESTDIR)$(MANPREFIX)/man1/sef.1
	chmod 644 $(DESTDIR)$(MANPREFIX)/man1/sef.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/sef $(DESTDIR)$(MANPREFIX)/man1/sef.1

.PHONY: all clean dist install uninstall
