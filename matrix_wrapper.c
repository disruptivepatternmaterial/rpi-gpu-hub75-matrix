#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <pthread.h>
#include <unistd.h>

#include "matrix_wrapper.h"

// Include the original library headers
#include "include/rpihub75.h"
#include "include/util.h"
#include "include/pixels.h"

// Helper: free the malloc'd slots in the args array built in matrix_wrapper_create.
// Indices that hold heap-allocated strings: 2,4,6,8,12,14,16,18,20,22,24,26,30
// and optionally 32 (shader_file) and 34 (dither, when emitted).
static void free_args(char **args, int count) {
    static const int heap_indices[] = {2, 4, 6, 8, 12, 14, 16, 18, 20, 22, 24, 26, 30, 32, 34};
    for (int k = 0; k < (int)(sizeof(heap_indices)/sizeof(heap_indices[0])); k++) {
        int i = heap_indices[k];
        if (i < count && args[i]) free(args[i]);
    }
}

matrix_wrapper_t* matrix_wrapper_create(int width, int height, int brightness,
                                        int fps, int bit_depth, double gamma,
                                        const char* tone_mapper,
                                        int panel_width, int panel_height,
                                        const char* pixel_order, int num_ports,
                                        int num_chains, int dither_level,
                                        int motion_blur_frames, const char* image_mapper,
                                        const char* shader_file) {
    matrix_wrapper_t* wrapper = malloc(sizeof(matrix_wrapper_t));
    if (!wrapper) return NULL;

    wrapper->pixel_buffer = malloc(width * height * 3);
    if (!wrapper->pixel_buffer) {
        free(wrapper);
        return NULL;
    }

    wrapper->width = width;
    wrapper->height = height;
    wrapper->running = false;
    wrapper->render_thread = 0;

    // Map "none" image_mapper to "u" (library passthrough).
    const char* effective_mapper = (strcmp(image_mapper, "none") == 0) ? "u" : image_mapper;

    // Duplicate const string args so getopt can't modify read-only memory.
    char* pixel_order_buf = strdup(pixel_order);
    char* mapper_buf      = strdup(effective_mapper);
    if (!pixel_order_buf || !mapper_buf) {
        free(pixel_order_buf);
        free(mapper_buf);
        free(wrapper->pixel_buffer);
        free(wrapper);
        return NULL;
    }

    // Build argv-style array for default_scene().
    // Fixed slots: indices are laid out as flag/value pairs.
    // We use a fixed-size array large enough for all options + shader + NULL.
    char* args[40];
    memset(args, 0, sizeof(args));
    int ai = 0;

    args[ai++] = "matrix_controller";

    // Allocate numeric argument buffers.
    args[ai++] = "-x"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", width);
    args[ai++] = "-y"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", height);
    args[ai++] = "-w"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", panel_width);
    args[ai++] = "-h"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", panel_height);
    args[ai++] = "-O"; args[ai++] = pixel_order_buf;
    args[ai++] = "-f"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", fps);
    args[ai++] = "-p"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", num_ports);
    args[ai++] = "-c"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", num_chains);
    args[ai++] = "-d"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", bit_depth);
    args[ai++] = "-g"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%.2f", gamma);
    args[ai++] = "-b"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", brightness);
    // Only pass -l when dither_level > 0 to avoid the fall-through in util.c that disables brightness jitter.
    if (dither_level > 0) {
        args[ai++] = "-l"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", dither_level);
    }
    args[ai++] = "-m"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%d", motion_blur_frames);
    args[ai++] = "-i"; args[ai++] = mapper_buf;
    args[ai++] = "-t"; args[ai] = malloc(32); if (!args[ai]) goto oom; snprintf(args[ai++], 32, "%s", tone_mapper);
    if (shader_file && shader_file[0] != '\0') {
        args[ai++] = "-s"; args[ai++] = (char*)shader_file;
    }
    args[ai] = NULL;

    // Reset getopt state so a second MatrixController instance in the same process
    // gets its options parsed correctly.
    optind = 1;
#ifdef __BSD_VISIBLE
    optreset = 1;
#endif

    wrapper->scene = default_scene(ai, args);

    // Free heap-allocated numeric buffers now that default_scene has consumed them.
    // Scan for malloc'd slots (flag strings are literals; value strings starting
    // at even offsets after each flag are heap if they were snprintf'd).
    for (int i = 0; i < ai; i++) {
        if (!args[i]) continue;
        // Skip string literals and the two strdup'd buffers (freed separately on error)
        if (args[i] == pixel_order_buf || args[i] == mapper_buf) continue;
        if (args[i] == (char*)shader_file) continue;
        // Flag strings are short literals; value buffers were malloc(32)
        if (args[i] != "matrix_controller" &&
            args[i][0] != '-') {
            free(args[i]);
            args[i] = NULL;
        }
    }
    free(pixel_order_buf);
    free(mapper_buf);

    if (!wrapper->scene) {
        free(wrapper->pixel_buffer);
        free(wrapper);
        return NULL;
    }

    // scene->image is allocated by default_scene via aligned_alloc; no need to re-alloc.
    // If for some reason it's missing, allocate it now.
    if (!wrapper->scene->image) {
        wrapper->scene->image = malloc(
            (size_t)wrapper->scene->width * wrapper->scene->height * wrapper->scene->stride);
        if (!wrapper->scene->image) {
            if (wrapper->scene->bcm_signalA) free(wrapper->scene->bcm_signalA);
            if (wrapper->scene->bcm_signalB) free(wrapper->scene->bcm_signalB);
            free(wrapper->scene);
            free(wrapper->pixel_buffer);
            free(wrapper);
            return NULL;
        }
    }

    return wrapper;

oom:
    // Free any already-allocated numeric buffers before returning.
    for (int i = 0; i < (int)(sizeof(args)/sizeof(args[0])); i++) {
        if (!args[i]) continue;
        if (args[i] == pixel_order_buf || args[i] == mapper_buf) continue;
        if (args[i] == (char*)shader_file) continue;
        if (args[i] != "matrix_controller" && args[i][0] != '-') {
            free(args[i]);
        }
    }
    free(pixel_order_buf);
    free(mapper_buf);
    free(wrapper->pixel_buffer);
    free(wrapper);
    return NULL;
}

void matrix_wrapper_destroy(matrix_wrapper_t* wrapper) {
    if (!wrapper) return;

    if (wrapper->scene) {
        // Free nested allocations made by default_scene (aligned_alloc in util.c).
        if (wrapper->scene->bcm_signalA) free(wrapper->scene->bcm_signalA);
        if (wrapper->scene->bcm_signalB) free(wrapper->scene->bcm_signalB);
        if (wrapper->scene->image)       free(wrapper->scene->image);
        free(wrapper->scene);
    }

    if (wrapper->pixel_buffer) {
        free(wrapper->pixel_buffer);
    }

    free(wrapper);
}

static void* render_thread_func(void* arg) {
    matrix_wrapper_t* wrapper = (matrix_wrapper_t*)arg;
    if (!wrapper || !wrapper->scene) return NULL;
    usleep(50000);
    render_forever(wrapper->scene);
    return NULL;
}

bool matrix_wrapper_start(matrix_wrapper_t* wrapper) {
    if (!wrapper || wrapper->running || !wrapper->scene) return false;

    wrapper->scene->do_render = true;
    wrapper->running = true;

    if (pthread_create(&wrapper->render_thread, NULL, render_thread_func, wrapper) != 0) {
        wrapper->running = false;
        wrapper->scene->do_render = false;
        return false;
    }

    return true;
}

void matrix_wrapper_stop(matrix_wrapper_t* wrapper) {
    if (!wrapper) return;

    wrapper->running = false;

    // Signal render_forever to exit its while(scene->do_render) loop.
    if (wrapper->scene) {
        wrapper->scene->do_render = false;
    }

    if (wrapper->render_thread != 0) {
        pthread_join(wrapper->render_thread, NULL);
        wrapper->render_thread = 0;
    }
}

void matrix_wrapper_set_pixel(matrix_wrapper_t* wrapper, int x, int y, int r, int g, int b) {
    if (!wrapper || !wrapper->pixel_buffer) return;

    if (x >= 0 && x < wrapper->width && y >= 0 && y < wrapper->height) {
        int index = (y * wrapper->width + x) * 3;
        wrapper->pixel_buffer[index]     = (uint8_t)r;
        wrapper->pixel_buffer[index + 1] = (uint8_t)g;
        wrapper->pixel_buffer[index + 2] = (uint8_t)b;
    }
}

void matrix_wrapper_clear(matrix_wrapper_t* wrapper) {
    if (!wrapper || !wrapper->pixel_buffer) return;

    memset(wrapper->pixel_buffer, 0, (size_t)wrapper->width * wrapper->height * 3);

    if (wrapper->scene && wrapper->scene->image) {
        // Use scene->stride so RGBA scenes (stride=4) are fully cleared.
        memset(wrapper->scene->image, 0,
               (size_t)wrapper->scene->width * wrapper->scene->height * wrapper->scene->stride);
    }
}

void matrix_wrapper_update(matrix_wrapper_t* wrapper) {
    if (!wrapper || !wrapper->running || !wrapper->scene || !wrapper->pixel_buffer) return;

    if (wrapper->scene->image) {
        // Use scene->stride; pixel_buffer is always RGB (stride 3).
        size_t buf_bytes   = (size_t)wrapper->width * wrapper->height * 3;
        size_t scene_bytes = (size_t)wrapper->scene->width * wrapper->scene->height
                             * wrapper->scene->stride;
        memcpy(wrapper->scene->image, wrapper->pixel_buffer,
               buf_bytes < scene_bytes ? buf_bytes : scene_bytes);
    }

    wrapper->scene->bcm_mapper(wrapper->scene, NULL);
    calculate_fps(wrapper->scene->fps, false);
}

int matrix_wrapper_get_width(matrix_wrapper_t* wrapper)  { return wrapper ? wrapper->width  : 0; }
int matrix_wrapper_get_height(matrix_wrapper_t* wrapper) { return wrapper ? wrapper->height : 0; }
bool matrix_wrapper_is_running(matrix_wrapper_t* wrapper){ return wrapper ? wrapper->running : false; }
