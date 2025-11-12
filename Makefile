include config.mk

SRC = slaw.c
OBJ = $(SRC:.c=.o)

all: slaw

config.h:
	cp config.def.h $@

slaw: config.h $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LIBS) $(LDLIBS)

.c.o:
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

clean:
	rm -f $(OBJ) slaw

install: all
	mkdir -p $(DESTDIR)$(BINDIR)
	cp -f slaw $(DESTDIR)$(BINDIR)
	chmod 755 $(DESTDIR)$(BINDIR)/slaw

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/slaw

.PHONY: all clean install uninstall
