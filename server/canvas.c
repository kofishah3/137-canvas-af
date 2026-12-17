#include "canvas.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#endif

#define CANVAS_FILE_MAGIC "CNVS"
#define CANVAS_FILE_HEADER_SIZE 8u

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

void canvas_clear(Canvas *c)
{
    memset(c->pixels, 0, canvas_pixel_count(c));
}

static void write_header(uint8_t *header, uint16_t width, uint16_t height)
{
    memcpy(header, CANVAS_FILE_MAGIC, 4);
    header[4] = (uint8_t)(width >> 8);
    header[5] = (uint8_t)width;
    header[6] = (uint8_t)(height >> 8);
    header[7] = (uint8_t)height;
}

static bool replace_file(const char *from, const char *to)
{
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(from, to) == 0;
#endif
}

bool canvas_save(const Canvas *c, const char *path)
{
    char temp_path[512];
    if (snprintf(temp_path, sizeof(temp_path), "%s.tmp", path) >= (int)sizeof(temp_path))
    {
        return false;
    }

    FILE *file = fopen(temp_path, "wb");
    if (file == NULL)
    {
        return false;
    }

    uint8_t header[CANVAS_FILE_HEADER_SIZE];
    write_header(header, c->width, c->height);
    size_t pixel_count = canvas_pixel_count(c);
    bool written = fwrite(header, 1, sizeof(header), file) == sizeof(header) &&
                   fwrite(c->pixels, 1, pixel_count, file) == pixel_count;
    if (fclose(file) != 0)
    {
        written = false;
    }
    if (!written)
    {
        remove(temp_path);
        return false;
    }

    if (!replace_file(temp_path, path))
    {
        remove(temp_path);
        return false;
    }
    return true;
}

static bool read_pixels(FILE *file, const Canvas *c, uint8_t *pixels, uint8_t color_count)
{
    uint8_t header[CANVAS_FILE_HEADER_SIZE];
    uint8_t expected_header[CANVAS_FILE_HEADER_SIZE];
    write_header(expected_header, c->width, c->height);

    if (fread(header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header, expected_header, sizeof(header)) != 0)
    {
        return false;
    }

    size_t pixel_count = canvas_pixel_count(c);
    if (fread(pixels, 1, pixel_count, file) != pixel_count || fgetc(file) != EOF)
    {
        return false;
    }

    for (size_t i = 0; i < pixel_count; i++)
    {
        if (pixels[i] >= color_count)
        {
            return false;
        }
    }
    return true;
}

CanvasLoadResult canvas_load(Canvas *c, const char *path, uint8_t color_count)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
    {
        return CANVAS_FILE_MISSING;
    }

    uint8_t *pixels = malloc(canvas_pixel_count(c));
    bool valid = pixels != NULL && read_pixels(file, c, pixels, color_count);
    fclose(file);

    if (valid)
    {
        memcpy(c->pixels, pixels, canvas_pixel_count(c));
    }
    free(pixels);
    return valid ? CANVAS_LOADED : CANVAS_FILE_INVALID;
}
