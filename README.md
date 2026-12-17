# canvas

A shared pixel canvas, like r/place. A C server holds the canvas and each player's pixel budget. Clients connect, place pixels, and see everyone's changes live.

- **TCP**: joining, loading the canvas, placing pixels, pixel updates
- **UDP**: live cursor positions
- everything in C99, raw sockets only, client GUI with raylib

## Layout

```
server/   the server
client/   the raylib client
common/   shared code
          protocol.h    message types, structs, color palette
          net_compat.h  windows vs posix socket differences
```

Any `.c` file you add to `server/`, `client/` or `common/` gets built automatically.

## Installing raylib

The server only needs a C compiler. The client also needs [raylib](https://www.raylib.com/).

**Windows (MSYS2)**: install [MSYS2](https://www.msys2.org/), open the **MSYS2 UCRT64** terminal, then run:
```
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-raylib make
```

**macOS**:
```
brew install raylib pkg-config
```

**Linux (Debian/Ubuntu)**:
```
sudo apt install build-essential pkg-config libraylib-dev
```
If your distro doesn't have `libraylib-dev`, build raylib from source:
```
sudo apt install build-essential git libasound2-dev libx11-dev libxrandr-dev libxi-dev \
    libgl1-mesa-dev libglu1-mesa-dev libxcursor-dev libxinerama-dev libwayland-dev libxkbcommon-dev
git clone --depth 1 https://github.com/raysan5/raylib.git
cd raylib/src && make PLATFORM=PLATFORM_DESKTOP && sudo make install
```

**Arch**: `sudo pacman -S raylib`

## Building and running

```
make server     # -> bin/server
make client     # -> bin/client
make clean
```
On Windows, run these in the MSYS2 UCRT64 terminal. You'll get `bin/server.exe` and `bin/client.exe`.

```
./bin/server
./bin/client
```
Start the server first. Each client asks for a name, then finds the server on its own (UDP broadcast on port 7779), so nobody types an IP address. Run several clients to see pixels show up on every window. "Done / next person" logs out for the next visitor, and so does a minute without input.

Each player can place up to a few pixels at once, and gets one back every few seconds. `-p` sets how many (default `1`, a plain cooldown) and `-c` how long one takes to come back in milliseconds, e.g. `./bin/server -p 10 -c 3000`. How the server works is in [SERVER_NETWORKING.md](SERVER_NETWORKING.md).

The canvas is saved to `canvas.bin` every few seconds and when you stop the server, and loaded again the next time it starts. To use another file, run `./bin/server -f my_canvas.bin`. To start with a blank canvas, delete the file.

Admin settings: start the server with a PIN, e.g. `./bin/server -a 2468`, then press **Ctrl+Shift+A** in any client and type the PIN. From there you can change the pixel budget and refill time for everyone, or clear the canvas. Without `-a` the settings stay off.

The first time it runs, Windows Firewall asks whether to allow the server: allow it on **private networks**, or other laptops won't find it. Stop the server with Ctrl+C.
