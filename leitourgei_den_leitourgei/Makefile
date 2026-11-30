CC = gcc
CFLAGS = -Wall -Wextra -g -pthread
LDFLAGS = -pthread
LDLIBS = -lrt

PROGS = start proc

.PHONY: all clean cleanipc

all: $(PROGS)

start: start.o
		$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
proc: proc.o 
		$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

#τα αντικείμενα εξαρτώνται από το κοινό header
start.o proc.o: common.h

#διαγραφή εκτελέσιμων, object files 
clean:
		rm -f $(PROGS) *.o

#διαγραφή της κοινόχρηστης μνήμης αν η start διακόπηκε (πχ με Ctrl-C)
cleanipc:
		rm -f /dev/shm/msgshm
