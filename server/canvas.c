#include "canvas.h"

#include <stdlib.h>

bool canvas_init(Canvas *c, uint16_t width, uint16_t height)
{
    if (c == NULL || width == 0 || height == 0)
    {
        return false;
    }
    c->pixels = calloc((size_t)width * (size_t)height, 1);
    if (c->pixels == NULL)
    {
        c->width = 0;
        c->height = 0;
        return false;
    }
    c->width = width;
    c->height = height;
    return true;
}

void canvas_free(Canvas *c)
{
    if (c == NULL)
    {
        return;
    }
    free(c->pixels);
    c->pixels = NULL;
    c->width = 0;
    c->height = 0;
}

bool canvas_in_bounds(const Canvas *c, uint16_t x, uint16_t y)
{
    return x < c->width && y < c->height;
}

uint8_t canvas_get(const Canvas *c, uint16_t x, uint16_t y)
{
    return c->pixels[(size_t)y * c->width + x];
}

void canvas_set(Canvas *c, uint16_t x, uint16_t y, uint8_t color)
{
    c->pixels[(size_t)y * c->width + x] = color;
}

size_t canvas_pixel_count(const Canvas *c)
{
    return (size_t)c->width * (size_t)c->height;
}
