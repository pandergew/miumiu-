CC = gcc
CFLAGS = -Wall -Wextra -g -pthread
LDFLAGS = -pthread
LDLIBS = -lrt

PROGS = start proc
SRCS = start.c proc.c common.h Makefile README.md
TAR = cw1.tar

.PHONY: all clean cleanipc tar

all: $(PROGS)

start: start.o
		$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
proc: proc.o 
		$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

#τα αντικείμενα εξαρτώνται από το κοινό header
start.o proc.o: common.h

#διαγραφή εκτελέσιμων, object files και του tar
clean:
		rm -f $(PROGS) *.o $(TAR)

#διαγραφή της κοινόχρηστης μνήμης αν η start διακόπηκε (πχ με Ctrl-C)
cleanipc:
		rm -f /dev/shm/msgshm
