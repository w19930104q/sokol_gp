// Test: drawing from two atlas textures with UV (source rect) and sampler
// switches must form a complete batch/binding key, so that every draw samples
// the correct texture source with the correct sampler.
//
// The scene draws three fixed quads side by side:
//   1. atlas A, nearest sampler, src rect (0,0,2,2)   -> solid red
//   2. atlas A, linear sampler,  src rect (0,0,4,4)   -> center pixel blends
//      all 4 quadrant colors of A into gray (~128,128,128)
//   3. atlas B, nearest sampler, src rect (2,2,2,2)   -> solid (10,20,30)
//
// Quad 2 reuses the same image as quad 1 with only the sampler changed, so it
// only renders correctly if a sampler switch re-applies the texture bindings.
// The test reads the framebuffer back and compares the pixels with the
// reference values, exiting non-zero on mismatch.

#define SOKOL_IMPL
#include "sokol_gfx.h"
#include "sokol_gp.h"
#include "sokol_app.h"
#include "sokol_glue.h"
#include "sokol_log.h"

#include <GL/gl.h> // for glReadPixels()

#include <stdio.h>
#include <stdlib.h>

#define WIDTH 192
#define HEIGHT 64

static sg_image img_a;
static sg_image img_b;
static sg_sampler nearest_smp;
static sg_sampler linear_smp;

// 4x4 atlas with 4 solid 2x2 quadrants: TL c0, TR c1, BL c2, BR c3.
static sg_image make_atlas(uint8_t c0[4], uint8_t c1[4], uint8_t c2[4], uint8_t c3[4]) {
    uint8_t pixels[4*4*4];
    uint8_t* quads[4] = {c0, c1, c2, c3};
    for (int y=0;y<4;++y) {
        for (int x=0;x<4;++x) {
            uint8_t* c = quads[(y/2)*2 + (x/2)];
            uint8_t* p = &pixels[(y*4 + x)*4];
            p[0]=c[0]; p[1]=c[1]; p[2]=c[2]; p[3]=c[3];
        }
    }
    sg_image_desc desc = {
        .width = 4,
        .height = 4,
        .pixel_format = SG_PIXELFORMAT_RGBA8,
        .data.subimage[0][0] = SG_RANGE(pixels),
    };
    return sg_make_image(&desc);
}

static void init(void) {
    sg_desc sgdesc = {
        .environment = sglue_environment(),
        .logger.func = slog_func
    };
    sg_setup(&sgdesc);
    if (!sg_isvalid()) {
        fprintf(stderr, "Failed to create Sokol GFX context!\n");
        exit(-1);
    }

    sgp_desc sgpdesc = {0};
    sgp_setup(&sgpdesc);
    if (!sgp_is_valid()) {
        fprintf(stderr, "Failed to create Sokol GP context: %s\n", sgp_get_error_message(sgp_get_last_error()));
        exit(-1);
    }

    // atlas A quadrants: TL red, TR green, BL blue, BR white
    img_a = make_atlas(
        (uint8_t[]){255, 0, 0, 255}, (uint8_t[]){0, 255, 0, 255},
        (uint8_t[]){0, 0, 255, 255}, (uint8_t[]){255, 255, 255, 255});
    // atlas B quadrants: TL yellow, TR magenta, BL cyan, BR (10,20,30)
    img_b = make_atlas(
        (uint8_t[]){255, 255, 0, 255}, (uint8_t[]){255, 0, 255, 255},
        (uint8_t[]){0, 255, 255, 255}, (uint8_t[]){10, 20, 30, 255});

    nearest_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_NEAREST,
        .mag_filter = SG_FILTER_NEAREST,
    });
    linear_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_LINEAR,
        .mag_filter = SG_FILTER_LINEAR,
    });
}

static int check_pixel(const uint8_t* buf, int x, int y, int er, int eg, int eb, int tol, const char* what) {
    // glReadPixels is bottom-left origin, sokol_gp screen space is top-left.
    const uint8_t* p = &buf[((HEIGHT-1-y)*WIDTH + x)*4];
    int dr = abs(p[0]-er), dg = abs(p[1]-eg), db = abs(p[2]-eb);
    if (dr > tol || dg > tol || db > tol || p[3] != 255) {
        fprintf(stderr, "FAIL: %s at (%d,%d): got (%d,%d,%d,%d), expected (%d,%d,%d,255) tol %d\n",
                what, x, y, p[0], p[1], p[2], p[3], er, eg, eb, tol);
        return 1;
    }
    printf("OK: %s at (%d,%d): got (%d,%d,%d,%d)\n", what, x, y, p[0], p[1], p[2], p[3]);
    return 0;
}

static void frame(void) {
    sgp_begin(WIDTH, HEIGHT);
    sgp_viewport(0, 0, WIDTH, HEIGHT);
    sgp_project(0.0f, (float)WIDTH, 0.0f, (float)HEIGHT);

    sgp_set_color(0.0f, 0.0f, 0.0f, 1.0f);
    sgp_clear();
    sgp_set_color(1.0f, 1.0f, 1.0f, 1.0f);

    // quad 1: atlas A top-left quadrant with nearest sampler
    sgp_set_image(0, img_a);
    sgp_set_sampler(0, nearest_smp);
    sgp_draw_textured_rect(0, (sgp_rect){0, 0, 64, 64}, (sgp_rect){0, 0, 2, 2});

    // quad 2: same atlas A, only the sampler switches to linear
    sgp_set_sampler(0, linear_smp);
    sgp_draw_textured_rect(0, (sgp_rect){64, 0, 64, 64}, (sgp_rect){0, 0, 4, 4});

    // quad 3: atlas B bottom-right quadrant, sampler switches back to nearest
    sgp_set_image(0, img_b);
    sgp_set_sampler(0, nearest_smp);
    sgp_draw_textured_rect(0, (sgp_rect){128, 0, 64, 64}, (sgp_rect){2, 2, 2, 2});

    sg_pass pass = {.swapchain = sglue_swapchain()};
    sg_begin_pass(&pass);
    sgp_flush();
    sgp_end();
    sg_end_pass();
    sg_commit();

    // verify pixels on the second frame, once a full frame was rendered
    if (sapp_frame_count() == 1) {
        uint8_t buf[WIDTH*HEIGHT*4];
        glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, buf);
        int fails = 0;
        // UV + pixel source: quad 1 samples atlas A top-left quadrant (red)
        fails += check_pixel(buf, 32, 32, 255, 0, 0, 0, "atlas A src (0,0,2,2) nearest");
        // sampler switch: quad 2 center blends A's 4 quadrants into gray
        fails += check_pixel(buf, 96, 32, 128, 128, 128, 28, "atlas A src (0,0,4,4) linear");
        // UV + pixel source: quad 3 samples atlas B bottom-right quadrant
        fails += check_pixel(buf, 160, 32, 10, 20, 30, 0, "atlas B src (2,2,2,2) nearest");
        fails += check_pixel(buf, 132, 4, 10, 20, 30, 0, "atlas B src (2,2,2,2) corner");
        if (fails == 0) {
            printf("PASS: dual-atlas UV, texture source and sampler switching match reference\n");
            exit(0);
        }
        fprintf(stderr, "FAIL: %d pixel check(s) mismatched\n", fails);
        exit(1);
    }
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
        .window_title = "Dual Atlas Batch Key Test (Sokol GP)",
        .logger.func = slog_func,
    };
}
