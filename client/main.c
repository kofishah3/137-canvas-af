#include "raylib.h"
#include "../common/protocol.h"

int main(void)
{
    InitWindow(800, 600, "canvas");
    SetTargetFPS(60);

    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(RAYWHITE);
        DrawText("hello from the client", 20, 20, 20, DARKGRAY);
        EndDrawing();
    }

    CloseWindow();
    return 0;
}
