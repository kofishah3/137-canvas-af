# make server   -> bin/server
# make client   -> bin/client
# make clean

CC      = gcc
CFLAGS  = -std=c99 -Wall -Wextra -O2

# any .c file you add to these folders gets built automatically
COMMON  = $(wildcard common/*.c)
SERVER  = $(wildcard server/*.c)
CLIENT  = $(wildcard client/*.c)
HEADERS = $(wildcard common/*.h server/*.h client/*.h)

UNAME := $(shell uname -s 2>/dev/null)
ifeq ($(OS),Windows_NT)
    WINDOWS = 1
endif
ifneq ($(findstring MINGW,$(UNAME))$(findstring MSYS,$(UNAME)),)
    WINDOWS = 1
endif

ifdef WINDOWS
    EXE         = .exe
    NET_LIBS    = -lws2_32
    RAYLIB_LIBS = -lraylib -lopengl32 -lgdi32 -lwinmm
else
    # sockets stuff is hidden under plain -std=c99
    CFLAGS += -D_POSIX_C_SOURCE=200809L
    ifeq ($(UNAME),Darwin)
        RAYLIB_FALLBACK = -lraylib -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo
    else
        RAYLIB_FALLBACK = -lraylib -lGL -lm -lpthread -ldl -lrt -lX11
    endif
    # use pkg-config if it knows about raylib, otherwise guess
    RAYLIB_CFLAGS := $(shell pkg-config --cflags raylib 2>/dev/null)
    RAYLIB_LIBS   := $(shell pkg-config --libs --static raylib 2>/dev/null || echo "$(RAYLIB_FALLBACK)")
    RAYLIB_LIBS   += -lm
endif

SERVER_LOGIC = $(filter-out server/main.c server/net_server.c,$(SERVER))

.PHONY: all server client test clean

all: server client

server: bin/server$(EXE)
client: bin/client$(EXE)

test: bin/test_game$(EXE)
	./bin/test_game$(EXE)

bin/server$(EXE): $(SERVER) $(COMMON) $(HEADERS) | bin
	$(CC) $(CFLAGS) $(SERVER) $(COMMON) -o $@ $(NET_LIBS)

bin/test_game$(EXE): tests/test_game.c $(SERVER_LOGIC) $(COMMON) $(HEADERS) | bin
	$(CC) $(CFLAGS) tests/test_game.c $(SERVER_LOGIC) $(COMMON) -o $@

bin/client$(EXE): $(CLIENT) $(COMMON) $(HEADERS) | bin
	$(CC) $(CFLAGS) $(RAYLIB_CFLAGS) $(CLIENT) $(COMMON) -o $@ $(RAYLIB_LIBS) $(NET_LIBS)

bin:
	mkdir -p bin

clean:
	rm -rf bin
