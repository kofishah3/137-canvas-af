#ifndef CANVAS_H
#define CANVAS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct
{
    uint16_t width;
    uint16_t height;
    uint8_t *pixels;
} Canvas;

typedef enum
{
    CANVAS_LOADED,
    CANVAS_FILE_MISSING,
    CANVAS_FILE_INVALID
} CanvasLoadResult;

bool canvas_init(Canvas *c, uint16_t width, uint16_t height);
void canvas_free(Canvas *c);
bool canvas_in_bounds(const Canvas *c, uint16_t x, uint16_t y);
uint8_t canvas_get(const Canvas *c, uint16_t x, uint16_t y);
void canvas_set(Canvas *c, uint16_t x, uint16_t y, uint8_t color);
size_t canvas_pixel_count(const Canvas *c);
void canvas_clear(Canvas *c);
bool canvas_save(const Canvas *c, const char *path);
CanvasLoadResult canvas_load(Canvas *c, const char *path, uint8_t color_count);

#endif
