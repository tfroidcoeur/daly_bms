#include "sdl_display.h"

#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_Window   *g_window;
static SDL_Renderer *g_renderer;
static SDL_Texture  *g_texture;
/* LVGL renders RGB565: two bytes per pixel, full screen. */
static uint8_t      *g_fb;
static uint32_t     *g_pixels;
static sim_display_cfg_t g_cfg;

/*
 * SIM_SHOW_GREY=1 skips the one-bit quantisation and shows LVGL's anti-aliased
 * render instead (mono mode only).
 *
 * This is a diagnostic, not a preview. The ST7305 is genuinely one bit per
 * pixel - its datasheet has no grayscale mode at all, and 0x3A (DTFORM) selects
 * SPI data packing, not colour depth - so the glass can never look like this.
 * Use it to see what the renderer produced before thresholding; judge the
 * design on the default view.
 */
static bool g_show_grey;

/*
 * Simulator colours for the mono preview.
 *
 * Pure black on white by default - it reads better on a monitor and in
 * screenshots. Set SIM_REFLECTIVE_TINT to 1 for the warm grey-green ground the
 * real panel actually has; the layout is identical either way, but the tinted
 * version is the honest preview of contrast on glass. Worth a look before
 * committing to anything that depends on fine contrast.
 */
#define SIM_REFLECTIVE_TINT 0

#if SIM_REFLECTIVE_TINT
#define INK   0xFF1A1A18u
#define PAPER 0xFFD8D8CEu
#else
#define INK   0xFF000000u
#define PAPER 0xFFFFFFFFu
#endif

/*
 * Mono mode: threshold LVGL's anti-aliased RGB565 to one bit with
 * cfg.px_is_paper - the exact rule the device applies - then paint it in the
 * panel's two colours. The window is therefore a true preview: the simulator
 * sees the same quantisation the glass will, not a softer anti-aliased version.
 *
 * Colour mode (px_is_paper == NULL): RGB565 is expanded straight to ARGB8888.
 */
static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    const int32_t   w   = area->x2 - area->x1 + 1;
    const uint16_t *src = (const uint16_t *)(const void *)px_map;

    const double cx  = (g_cfg.hor_res - 1) / 2.0;
    const double cy  = (g_cfg.ver_res - 1) / 2.0;
    const double rad = (g_cfg.hor_res < g_cfg.ver_res ? g_cfg.hor_res
                                                      : g_cfg.ver_res) / 2.0;

    for (int32_t y = area->y1; y <= area->y2; y++) {
        const int32_t row = y - area->y1;
        for (int32_t x = area->x1; x <= area->x2; x++) {
            const uint16_t px = src[row * w + (x - area->x1)];
            uint32_t out;

            if (g_cfg.px_is_paper == NULL) {
                const uint32_t r5 = (uint32_t)(px >> 11) & 0x1F;
                const uint32_t g6 = (uint32_t)(px >> 5) & 0x3F;
                const uint32_t b5 = (uint32_t)px & 0x1F;
                const uint32_t r = (r5 << 3) | (r5 >> 2);
                const uint32_t g = (g6 << 2) | (g6 >> 4);
                const uint32_t b = (b5 << 3) | (b5 >> 2);
                out = 0xFF000000u | (r << 16) | (g << 8) | b;
            } else if (g_show_grey) {
                /* LVGL's anti-aliased output, before the panel's one-bit
                 * quantisation. Useful only for seeing what the renderer
                 * produced - the glass cannot show this. */
                const uint32_t r = (uint32_t)((px >> 11) & 0x1F) << 3;
                const uint32_t g = (uint32_t)((px >> 5) & 0x3F) << 2;
                const uint32_t b = (uint32_t)(px & 0x1F) << 3;
                const uint32_t l = (r * 77u + g * 151u + b * 28u) >> 8;
                out = 0xFF000000u | (l << 16) | (l << 8) | l;
            } else {
                out = g_cfg.px_is_paper(px) ? PAPER : INK;
            }

            if (g_cfg.round_mask) {
                const double dx = x - cx, dy = y - cy;
                if (dx * dx + dy * dy > rad * rad) {
                    out = 0xFF000000u;
                }
            }
            g_pixels[y * g_cfg.hor_res + x] = out;
        }
    }

    if (lv_display_flush_is_last(disp)) {
        SDL_UpdateTexture(g_texture, NULL, g_pixels,
                          g_cfg.hor_res * (int)sizeof(uint32_t));
        SDL_RenderClear(g_renderer);
        SDL_RenderCopy(g_renderer, g_texture, NULL, NULL);
        SDL_RenderPresent(g_renderer);
    }
    lv_display_flush_ready(disp);
}

lv_display_t *sim_display_init(const sim_display_cfg_t *cfg)
{
    g_cfg = *cfg;
    const size_t npx = (size_t)g_cfg.hor_res * (size_t)g_cfg.ver_res;
    g_fb     = calloc(npx, 2);
    g_pixels = calloc(npx, sizeof *g_pixels);
    if (!g_fb || !g_pixels) {
        fprintf(stderr, "sim display: out of memory\n");
        return NULL;
    }

    g_show_grey = getenv("SIM_SHOW_GREY") != NULL;
    if (g_show_grey && g_cfg.px_is_paper) {
        fprintf(stderr, "SIM_SHOW_GREY: showing LVGL's anti-aliased output; "
                        "the panel cannot render this\n");
    }

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return NULL;
    }

    g_window = SDL_CreateWindow(g_cfg.title,
                                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                g_cfg.visible_w * g_cfg.zoom,
                                g_cfg.visible_h * g_cfg.zoom,
                                SDL_WINDOW_SHOWN);
    if (!g_window) {
        fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        return NULL;
    }
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    g_texture  = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888,
                                   SDL_TEXTUREACCESS_STREAMING,
                                   g_cfg.hor_res, g_cfg.ver_res);

    for (size_t i = 0; i < npx; i++) {
        g_pixels[i] = g_cfg.px_is_paper ? PAPER : 0xFF000000u;
    }

    lv_display_t *disp = lv_display_create(g_cfg.hor_res, g_cfg.ver_res);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, g_fb, NULL, (uint32_t)(npx * 2),
                           LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(disp, flush_cb);
    return disp;
}

static void (*g_click_cb)(void *ctx);
static void *g_click_ctx;

void sim_set_click_cb(void (*cb)(void *ctx), void *ctx)
{
    g_click_cb  = cb;
    g_click_ctx = ctx;
}

static void (*g_xkey_cb)(char key, void *ctx);
static void *g_xkey_ctx;

void sim_set_extra_key_cb(void (*cb)(char key, void *ctx), void *ctx)
{
    g_xkey_cb  = cb;
    g_xkey_ctx = ctx;
}

static int32_t g_ptr_x, g_ptr_y;
static bool    g_ptr_down;

static void pointer_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = g_ptr_x;
    data->point.y = g_ptr_y;
    data->state   = g_ptr_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

lv_indev_t *sim_display_add_pointer(void)
{
    lv_indev_t *indev = lv_indev_create();
    if (indev) {
        lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(indev, pointer_read_cb);
    }
    return indev;
}

bool sim_poll_events(void (*on_key)(char key, void *ctx), void *ctx)
{
    SDL_Event e;

    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) {
            return false;
        }
        if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT &&
            g_click_cb) {
            g_click_cb(g_click_ctx);
        }
        {
            const int zoom = g_cfg.zoom > 0 ? g_cfg.zoom : 1;
            if (e.type == SDL_MOUSEMOTION) {
                g_ptr_x = e.motion.x / zoom;
                g_ptr_y = e.motion.y / zoom;
            } else if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {
                if (e.button.button == SDL_BUTTON_LEFT) {
                    g_ptr_x    = e.button.x / zoom;
                    g_ptr_y    = e.button.y / zoom;
                    g_ptr_down = e.type == SDL_MOUSEBUTTONDOWN;
                }
            }
        }
        if (e.type == SDL_KEYDOWN) {
            switch (e.key.keysym.sym) {
            case SDLK_ESCAPE:
            case SDLK_q:
                return false;
            /* One usable button: `n` is a press, `N` a long press. */
            case SDLK_n:
                if (on_key) {
                    on_key(e.key.keysym.mod & KMOD_SHIFT ? 'N' : 'n', ctx);
                }
                break;
            case SDLK_d:
            case SDLK_t:
                if (g_xkey_cb) {
                    g_xkey_cb(e.key.keysym.sym == SDLK_d ? 'd' : 't', g_xkey_ctx);
                }
                break;
            default:
                break;
            }
        }
    }
    return true;
}

bool sim_screenshot(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "screenshot: cannot write %s\n", path);
        return false;
    }
    /* Binary PPM of the visible area exactly as it will look. */
    fprintf(f, "P6\n%d %d\n255\n", g_cfg.visible_w, g_cfg.visible_h);
    for (int y = 0; y < g_cfg.visible_h; y++) {
        for (int x = 0; x < g_cfg.visible_w; x++) {
            const uint32_t px = g_pixels[y * g_cfg.hor_res + x];
            const uint8_t rgb[3] = { (uint8_t)(px >> 16), (uint8_t)(px >> 8),
                                     (uint8_t)px };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    return true;
}

void sim_deinit(void)
{
    if (g_texture)  SDL_DestroyTexture(g_texture);
    if (g_renderer) SDL_DestroyRenderer(g_renderer);
    if (g_window)   SDL_DestroyWindow(g_window);
    SDL_Quit();
    free(g_fb);
    free(g_pixels);
    g_fb = NULL;
    g_pixels = NULL;
}
