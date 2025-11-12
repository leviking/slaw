VERSION = 0.1

# paths
PREFIX  = /usr/local
BINDIR  = $(PREFIX)/bin
MANDIR  = $(PREFIX)/share/man
MAN1DIR = $(MANDIR)/man1

CC      = cc
CFLAGS  = -std=c99 -Wall -Wextra -pedantic -O2
CPPFLAGS= -DVERSION=\"$(VERSION)\"
LDFLAGS =
LDLIBS  = 
LIBS    = 

# uncomment to point at a local libgrapheme build
# CFLAGS += -I../libgrapheme
# LIBS   += -L../libgrapheme -lgrapheme
