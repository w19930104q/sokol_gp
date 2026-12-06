// Regression test for splitting SGP line batches before the UINT16 index
// boundary.  It draws 70,000 independent line segments (more than 65,535) in
// one logical batch, reads back the framebuffer and verifies every line.
//
// The trace hook also observes the large sg_draw() chunks.  The implementation
// must align chunk boundaries to complete GL_LINES pairs, so a split never
// pairs the end of one segment with the beginning of the next segment.

#define SOKOL_TRACE_HOOKS
#define SOKOL_IMPL
#include "sokol_gfx.h"
#include "sokol_gp.h"
#include "sokol_app.h"
#include "sokol_glue.h"
#include "sokol_log.h"

#include <GL/gl.h>

#include <stdio.h>
#include <stdlib.h>

#define WIDTH 1024
#define HEIGHT 768
#define LINE_COUNT 70000u
#define COLS 100u
#define MAX_CHUNKS 16

static sgp_line lines[LINE_COUNT];
static uint32_t g_large_chunk_count;
static uint32_t g_chunk_vertices[MAX_CHUNKS];

static void trace_draw(int base_element, int num_elements, int num_instances, void* user_data) {
    (void)base_element;
    (void)num_instances;
    (void)user_data;
    if (num_elements > 1000 && g_large_chunk_count < MAX_CHUNKS) {
        g_chunk_vertices[g_large_chunk_count++] = (uint32_t)num_elements;
    }
}

static int pixel_white(const uint8_t* buf, int x, int y, int tol) {
    const uint8_t* p = &buf[((HEIGHT - 1 - y) * WIDTH + x) * 4];
    return p[0] >= 255 - tol && p[1] >= 255 - tol && p[2] >= 255 - tol && p[3] == 255;
}

static int pixel_black(const uint8_t* buf, int x, int y) {
    const uint8_t* p = &buf[((HEIGHT - 1 - y) * WIDTH + x) * 4];
    return p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 255;
}

static void init(void) {
    sg_desc sgdesc = {
        .environment = sglue_environment(),
        .logger.func = slog_func,
    };
    sg_setup(&sgdesc);
    if (!sg_isvalid()) {
        fprintf(stderr, "Failed to create Sokol GFX context!\n");
        exit(2);
    }

    sg_trace_hooks hooks = {0};
    hooks.draw = trace_draw;
    sg_install_trace_hooks(&hooks);

    // 140,000 line vertices are required for 70,000 independent segments.
    sgp_desc sgpdesc = {
        .max_vertices = LINE_COUNT * 2u + 64u,
        .max_commands = 1024,
    };
    sgp_setup(&sgpdesc);
    if (!sgp_is_valid()) {
        fprintf(stderr, "Failed to create SGP GP context: %s\n",
                sgp_get_error_message(sgp_get_last_error()));
        exit(2);
    }

    for (uint32_t i = 0; i < LINE_COUNT; ++i) {
        uint32_t col = i % COLS;
        uint32_t row = i / COLS;
        float x0 = 8.0f + (float)col * 10.0f;
        float y = 8.0f + (float)row;
        lines[i].a.x = x0;
        lines[i].a.y = y;
        lines[i].b.x = x0 + 8.0f;
        lines[i].b.y = y;
    }
}

static void frame(void) {
    g_large_chunk_count = 0;
    sgp_begin(WIDTH, HEIGHT);
    sgp_viewport(0, 0, WIDTH, HEIGHT);
    sgp_project(0.0f, (float)WIDTH, 0.0f, (float)HEIGHT);

    sgp_set_color(0.0f, 0.0f, 0.0f, 1.0f);
    sgp_clear();
    sgp_set_color(1.0f, 1.0f, 1.0f, 1.0f);
    sgp_draw_lines(lines, LINE_COUNT);

    sg_pass pass = { .swapchain = sglue_swapchain() };
    sg_begin_pass(&pass);
    sgp_flush();
    sgp_end();
    sg_end_pass();
    sg_commit();

    if (sapp_frame_count() != 1) {
        return;
    }

    uint8_t* buf = (uint8_t*)malloc((size_t)WIDTH * HEIGHT * 4u);
    if (!buf) {
        fprintf(stderr, "Out of memory reading framebuffer\n");
        exit(2);
    }
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, buf);

    int fails = 0;
    uint32_t first_bad_line = UINT32_MAX;
    for (uint32_t i = 0; i < LINE_COUNT; ++i) {
        uint32_t col = i % COLS;
        uint32_t row = i / COLS;
        int x = (int)(8.0f + (float)col * 10.0f + 4.0f);
        int y = (int)(8.0f + (float)row);
        if (!pixel_white(buf, x, y, 24)) {
            if (first_bad_line == UINT32_MAX) {
                first_bad_line = i;
                const uint8_t* p = &buf[((HEIGHT - 1 - y) * WIDTH + x) * 4];
                fprintf(stderr, "FAIL: line %u center (%d,%d) rgba=(%u,%u,%u,%u)\n",
                        i, x, y, p[0], p[1], p[2], p[3]);
            }
            ++fails;
        }
    }
    if (fails) {
        fprintf(stderr, "FAIL: %d line center pixel check(s) mismatched; first=%u\n",
                fails, first_bad_line);
    } else {
        printf("OK: all %u line centers are white\n", LINE_COUNT);
    }

    // The one-pixel gaps between neighboring segments in each grid row must
    // remain background.  A split that pairs vertices across a chunk boundary
    // would add an unintended bridge at a boundary.
    int gap_fails = 0;
    for (uint32_t row = 0; row < LINE_COUNT / COLS; ++row) {
        int y = (int)(8.0f + (float)row);
        for (uint32_t col = 0; col + 1 < COLS; ++col) {
            int x = (int)(17.0f + (float)col * 10.0f);
            if (!pixel_black(buf, x, y)) {
                if (gap_fails < 16) {
                    const uint8_t* p = &buf[((HEIGHT - 1 - y) * WIDTH + x) * 4];
                    fprintf(stderr, "FAIL: unexpected bridge/gap pixel at (%d,%d) rgba=(%u,%u,%u,%u)\n",
                            x, y, p[0], p[1], p[2], p[3]);
                }
                ++gap_fails;
            }
        }
    }
    if (gap_fails) {
        fprintf(stderr, "FAIL: %d gap pixel check(s) were not black\n", gap_fails);
    } else {
        printf("OK: all grid gaps remain free of cross-segment lines\n");
    }

    printf("TRACE: large line chunks=%u", g_large_chunk_count);
    for (uint32_t i = 0; i < g_large_chunk_count; ++i) {
        printf(" [%u]=%u", i, g_chunk_vertices[i]);
    }
    printf("\n");

    int chunk_ok = (g_large_chunk_count == 3 &&
                    g_chunk_vertices[0] == 65534u &&
                    g_chunk_vertices[1] == 65534u &&
                    g_chunk_vertices[2] == 8932u);
    if (!chunk_ok) {
        fprintf(stderr, "FAIL: expected topology-aligned chunks 65534,65534,8932, got %u\n",
                g_large_chunk_count);
        fails += 1;
    } else {
        printf("OK: 70,000 lines split into topology-aligned batches before UINT16 overflow\n");
    }

    free(buf);
    if (fails == 0 && gap_fails == 0) {
        printf("PASS: index-batch overflow pixels and batch boundaries are correct\n");
        exit(0);
    }
    exit(1);
}

static void cleanup(void) {
    sgp_shutdown();
    sg_shutdown();
}

sapp_desc sokol_main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    return (sapp_desc){
        .init_cb = init,
        .frame_cb = frame,
        .cleanup_cb = cleanup,
        .width = WIDTH,
        .height = HEIGHT,
        .window_title = "SGP Index Batch Overflow Test",
        .logger.func = slog_func,
    };
}
