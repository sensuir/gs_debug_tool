# UCom — 串口助手
# Intended path: D:\dev\tools\UCom
#
# Cross-compile from Linux:
#   make
# Native MinGW on Windows:
#   mingw32-make CC=gcc WINDRES=windres HOST=
# Native MSVC:
#   build.bat

HOST     ?= i686
ifeq ($(HOST),)
CC       := gcc
WINDRES  := windres
else
CC       := $(HOST)-w64-mingw32-gcc
WINDRES  := $(HOST)-w64-mingw32-windres
endif

SRC      := src/ucom.c src/serial.c
RES      := build/ucom-$(or $(HOST),native).res
OUT      := dist/UCom.exe

CFLAGS   := -Os -s -municode -mwindows -fno-ident \
            -ffunction-sections -fdata-sections \
            -fno-asynchronous-unwind-tables -fno-unwind-tables \
            -finput-charset=UTF-8 \
            -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_WIN32_WINNT=0x0601 \
            -Wall -Wextra
LDFLAGS  := -static -static-libgcc -Wl,--gc-sections -Wl,--nxcompat -Wl,--dynamicbase \
            -lcomdlg32 -lcomctl32 -lgdi32 -luser32 -lkernel32

.PHONY: all clean x64

all: $(OUT)

build:
	mkdir -p build dist

$(RES): src/ucom.rc src/ucom.manifest | build
	$(WINDRES) -I src $< -O coff -o $@

$(OUT): $(SRC) src/ucom.h src/serial.h $(RES) | build
	$(CC) $(CFLAGS) -o $@ $(SRC) $(RES) $(LDFLAGS)
	@echo "built $@"
	@ls -l $@

x64:
	$(MAKE) HOST=x86_64 OUT=dist/UCom64.exe

clean:
	rm -rf build dist
