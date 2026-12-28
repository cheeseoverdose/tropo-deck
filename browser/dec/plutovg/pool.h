/* For Tropo: the memory that a drawing takes is counted and limited, and running out of it leads out of the drawing at once
 * (front/svgdraw.c). This is put before every file of plutovg and plutosvg */
#ifndef SVG_POOL_H
#define SVG_POOL_H
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
void *svg_malloc(size_t n);
void *svg_calloc(size_t n, size_t each);
void *svg_realloc(void *p, size_t n);
void svg_free(void *p);
#define malloc svg_malloc
#define calloc svg_calloc
#define realloc svg_realloc
#define free svg_free
#define PLUTOVG_BUILD_STATIC
#define PLUTOSVG_BUILD_STATIC
#endif
