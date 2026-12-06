// Pixel acceptance for a scissor rectangle transformed by nested SGP transforms.
//
// The scene applies the same translate/rotate/scale chain to the scissor box
// and to five overlapping primitives: two rectangles, two filled triangles and
// a line. The expected sample positions are computed independently with the
// same fixed affine chain. The test also samples points inside the rotated
// box's axis-aligned bounding area but outside the rotated quadrilateral;
// those pixels must remain the clear color. This distinguishes exact convex
// clipping from a coarse axis-aligned scissor approximation.
//
// Build with the repository Makefile target `make check`. The GL backend test
// reads the default framebuffer back after one rendered frame and exits non-zero
// when an independent geometry sample disagrees.

#define SOKOL_IMPL
#include "sokol_gfx.h"
#include "sokol_gp.h"
#include "sokol_app.h"
#include "sokol_glue.h"
#include "sokol_log.h"

#include <GL/gl.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define WIDTH 256
#define HEIGHT 256
#define ANGLE 0.37f
#define SCALE_X 1.35f
#define SCALE_Y 0.82f
#define CENTER_X ((float)WIDTH * 0.5f)
#define CENTER_Y ((float)HEIGHT * 0.5f)

static uint8_t framebuffer[WIDTH * HEIGHT * 4];
static int check_failures;

static void init(void) {
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .logger.func = slog_func,
    });
    sgp_setup(&(sgp_desc){0});
    if (!sgp_is_valid()) {
        fprintf(stderr, "Failed to initialize SGP: %s\n", sgp_get_error_message(sgp_get_last_error()));
        exit(1);
    }
}

/* Independent CPU mapping for the fixed nested transform chain:
   translate(center) * rotate(angle) * scale(sx, sy). */
static sgp_vec2 reference_map(float x, float y) {
    float sx = x * SCALE_X;
    float sy = y * SCALE_Y;
    float c = cosf(ANGLE);
    float s = sinf(ANGLE);
    return (sgp_vec2){
        CENTER_X + c * sx - s * sy,
        CENTER_Y + s * sx + c * sy,
    };
}

static int check_pixel(const char* name, int x, int y,
                      uint8_t expected_r, uint8_t expected_g, uint8_t expected_b,
                      int tolerance) {
    const uint8_t* pixel = &framebuffer[((HEIGHT - 1 - y) * WIDTH + x) * 4];
    int dr = abs((int)pixel[0] - (int)expected_r);
    int dg = abs((int)pixel[1] - (int)expected_g);
    int db = abs((int)pixel[2] - (int)expected_b);
    if (dr > tolerance || dg > tolerance || db > tolerance || pixel[3] != 255) {
        fprintf(stderr,
                "FAIL: %s at (%d,%d): got (%d,%d,%d,%d), expected (%d,%d,%d,255) tolerance %d\n",
                name, x, y, pixel[0], pixel[1], pixel[2], pixel[3],
                expected_r, expected_g, expected_b, tolerance);
        ++check_failures;
        return 1;
    }
    printf("OK: %s at (%d,%d) = (%d,%d,%d)\n", name, x, y, pixel[0], pixel[1], pixel[2]);
    return 0;
}

static int check_mapped_pixel(const char* name, float local_x, float local_y,
                             uint8_t r, uint8_t g, uint8_t b, int tolerance) {
    sgp_vec2 screen = reference_map(local_x, local_y);
    int x = (int)lroundf(screen.x);
    int y = (int)lroundf(screen.y);
    return check_pixel(name, x, y, r, g, b, tolerance);
}

static void frame(void) {
    sgp_begin(WIDTH, HEIGHT);
    sgp_viewport(0, 0, WIDTH, HEIGHT);
    sgp_project(0.0f, (float)WIDTH, 0.0f, (float)HEIGHT);

    sgp_set_color(0.02f, 0.02f, 0.03f, 1.0f);
    sgp_clear();
    sgp_reset_color();

    sgp_push_transform();
    sgp_translate(CENTER_X, CENTER_Y);
    sgp_push_transform();
    sgp_rotate(ANGLE);
    sgp_push_transform();
    sgp_scale(SCALE_X, SCALE_Y);

    /* The clip rectangle is specified in the same local canvas coordinates as
       the primitives below. Its integer corners pass through the same MVP. */
    sgp_scissor(-54, -42, 108, 84);

    sgp_set_color(0.90f, 0.08f, 0.08f, 1.0f);
    sgp_draw_filled_rect(-70.0f, -50.0f, 80.0f, 100.0f);

    sgp_set_color(0.05f, 0.85f, 0.20f, 1.0f);
    sgp_draw_filled_triangle(-20.0f, -60.0f, 70.0f, -10.0f, -30.0f, 70.0f);

    sgp_set_color(0.08f, 0.25f, 0.95f, 1.0f);
    sgp_draw_filled_rect(10.0f, -30.0f, 70.0f, 60.0f);

    sgp_set_color(1.0f, 0.85f, 0.05f, 1.0f);
    sgp_draw_line(-80.0f, 0.0f, 80.0f, 10.0f);

    sgp_set_color(0.95f, 0.10f, 0.85f, 1.0f);
    sgp_draw_filled_triangle(-60.0f, 40.0f, 20.0f, 20.0f, 10.0f, 80.0f);

    sgp_reset_scissor();
    sgp_pop_transform();
    sgp_pop_transform();
    sgp_pop_transform();

    sg_pass pass = {.swapchain = sglue_swapchain()};
    sg_begin_pass(&pass);
    sgp_flush();
    sgp_end();
    sg_end_pass();
    sg_commit();

    if (sapp_frame_count() == 1) {
        glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, framebuffer);
        check_failures = 0;

        /* Interior samples for each primitive after the shared transform and clip. */
        check_mapped_pixel("red rectangle", -35.0f, -10.0f, 229, 20, 20, 6);
        check_mapped_pixel("green triangle", -12.0f, -35.0f, 12, 216, 51, 6);
        check_mapped_pixel("blue rectangle", 40.0f, 0.0f, 20, 63, 242, 6);
        check_mapped_pixel("yellow line", -10.0f, 4.375f, 255, 216, 12, 8);
        check_mapped_pixel("magenta triangle", -20.0f, 38.0f, 242, 25, 216, 6);

        /* These points are inside the coarse axis-aligned bounds of the rotated
           clip box, but outside the rotated quadrilateral itself. */
        check_pixel("rotated clip top excluded corner", 121, 76, 5, 5, 7, 6);
        check_pixel("rotated clip right excluded corner", 200, 150, 5, 5, 7, 6);
        check_pixel("rotated clip lower-left excluded corner", 90, 150, 5, 5, 7, 6);
        check_pixel("rotated clip lower-right excluded corner", 190, 170, 5, 5, 7, 6);

        if (check_failures == 0) {
            printf("PASS: transformed scissor pixels match independent geometry reference\n");
            exit(0);
        }
        fprintf(stderr, "FAIL: %d transformed-scissor pixel check(s) mismatched\n", check_failures);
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
        .window_title = "Transformed Scissor Pixel Test (Sokol GP)",
        .logger.func = slog_func,
    };
}
