# Makefile — programs of bin/ (the only Makefile in this tree)
#
#   make            compiles every program that is out of date (bin/<name>/<name>.c -> bin/<name>.exe)
#   make -j4        the same, four at a time
#   make ls.exe     only one program
#   make note-test  builds and runs the test suite of note (note/tests/note_test.c)
#   make clean      removes the .exe files built from here
#   make list       shows what is built from here
#
# Run from bin/ (or from the root: make bin / make -C bin). Other compiler: make CC=gcc

SHELL = cmd.exe

CC     = clang
CFLAGS = -O2 -Wall $(if $(WERROR),-Werror)

# unix-style programs: wmain, shared bin/common.h
UNIX_PROGS = ls cat mkdir rm cp mv touch head tail wc sort grep kill pwd sleep tee uniq du find ps masterkill xargs core color show qrc
# stand-alone tools and games: one .c each, no common.h
TOOL_PROGS = cube pong brick dump

# model3d needs raylib (RAYLIB = its src folder with raylib.h and libraylib.a); without it the program is skipped
RAYLIB ?= C:/raylib/src
MODEL3D_EXE = $(if $(wildcard $(RAYLIB)/libraylib.a),model3d.exe)

UNIX_EXES = $(addsuffix .exe,$(UNIX_PROGS))
TOOL_EXES = $(addsuffix .exe,$(TOOL_PROGS)) ascii.exe vplay.exe note.exe $(MODEL3D_EXE)
EXES      = $(UNIX_EXES) $(TOOL_EXES)

NOTE_SRCS = $(wildcard note/src/*.c)
NOTE_HDRS = $(wildcard note/src/*.h)
NOTE_TEST = note/tests/note_test.exe

.PHONY: all clean list note-test

all: $(EXES)

list:
	@echo $(EXES)

# one rule per program (make only replaces the first % of a prerequisite, so %/%.c is not possible)
define UNIX_RULE
$(1).exe: $(1)/$(1).c common.h
	$$(CC) $$(CFLAGS) -municode $$< -o $$@
endef
define TOOL_RULE
$(1).exe: $(1)/$(1).c
	$$(CC) $$(CFLAGS) -s $$< -o $$@
endef
$(foreach p,$(UNIX_PROGS),$(eval $(call UNIX_RULE,$(p))))
$(foreach p,$(TOOL_PROGS),$(eval $(call TOOL_RULE,$(p))))

# asc/ascii.c builds ascii.exe
ascii.exe: asc/ascii.c
	$(CC) $(CFLAGS) -s $< -o $@

# vplay: wWinMain (-municode), no console (-mwindows). Media Foundation first
# (mfplat mfuuid; d3d11 dxgi dxguid = frame server swap chain and video processor),
# DirectShow as fallback for what MF has no decoder for (strmiids: the installed
# filters, LAV from K-Lite); dwmapi = DwmFlush pacing, msimg32 = AlphaBlend of the bar
VPLAY_SRCS = vplay/vplay.c vplay/dshow.c
VPLAY_LIBS = -lmfplat -lmfuuid -ld3d11 -ldxgi -ldxguid -ldwmapi -lmsimg32 -lstrmiids \
             -lgdi32 -luser32 -lshell32 -lole32 -loleaut32 -luuid

vplay.exe: $(VPLAY_SRCS) vplay/dshow.h
	$(CC) $(CFLAGS) -std=c99 -s -municode -mwindows $(VPLAY_SRCS) $(VPLAY_LIBS) -o $@

# model3d: raylib viewer, static, no console (-mwindows)
model3d.exe: model3d/model3d.c
	$(CC) -O3 -Wall $(if $(WERROR),-Werror) -s -mwindows -I$(RAYLIB) $< -L$(RAYLIB) -lraylib -lopengl32 -lgdi32 -lwinmm -lshell32 -luser32 -o $@

# note: several sources; note.cfg is read from the folder of note.exe
note.exe: $(NOTE_SRCS) $(NOTE_HDRS)
	$(CC) $(CFLAGS) -s $(NOTE_SRCS) -lshell32 -o $@

$(NOTE_TEST): note/tests/note_test.c
	$(CC) $(CFLAGS) $< -lshell32 -o $@

# opens note in a hidden console, types and checks the screen and the files
note-test: note.exe $(NOTE_TEST)
	$(subst /,\,$(NOTE_TEST)) note.exe

clean:
	-del /q $(EXES) $(subst /,\,$(NOTE_TEST)) 2>nul
