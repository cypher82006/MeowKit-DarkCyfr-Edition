#pragma once
#include <stddef.h>
#include <stdlib.h>
#include <esp_heap_caps.h>

static inline void * lv_psram_malloc(size_t size)
{
    void * p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(size);
}

static inline void * lv_psram_realloc(void * ptr, size_t size)
{
    void * p = heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : realloc(ptr, size);
}

static inline void lv_psram_free(void * ptr)
{
    heap_caps_free(ptr);
}
