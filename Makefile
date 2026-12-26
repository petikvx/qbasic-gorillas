CC        = gcc
CC_WIN32  = i686-w64-mingw32-gcc
CC_WIN64  = x86_64-w64-mingw32-gcc

CFLAGS        = -O2 -Wall -Wextra $(shell sdl2-config --cflags)
LDFLAGS       = $(shell sdl2-config --libs) -lm
WIN_CFLAGS    = -O2 -Wall -Wextra -mwindows -static -static-libgcc
WIN_LDFLAGS   = -lgdi32 -lwinmm -luser32 -lkernel32 -lm

.PHONY: all linux win32 win64 clean run

all: linux win32 win64

linux: gorillas
win32: gorillas-win32-xp.exe
win64: gorillas-win64.exe

gorillas: gorillas.c assets.h
	$(CC) $(CFLAGS) -o $@ gorillas.c $(LDFLAGS)

# PE32 (32-bit, subsystem 5.01 = Windows XP SP1/SP2/SP3 compatible, 0 external DLL)
gorillas-win32-xp.exe: gorillas.c assets.h
	$(CC_WIN32) $(WIN_CFLAGS) -Wl,--subsystem,windows:5.01 -o $@ gorillas.c $(WIN_LDFLAGS)

# PE32+ (64-bit, subsystem 5.02 = Windows XP x64 / Vista / 7 / 10 / 11, 0 external DLL)
gorillas-win64.exe: gorillas.c assets.h
	$(CC_WIN64) $(WIN_CFLAGS) -Wl,--subsystem,windows:5.02 -o $@ gorillas.c $(WIN_LDFLAGS)

run: gorillas
	./gorillas

clean:
	rm -f gorillas gorillas-win32-xp.exe gorillas-win64.exe
