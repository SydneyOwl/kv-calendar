#define _DEFAULT_SOURCE

#include "desktop.h"
#include "device.h"
#include "ui.h"
#include "auth.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <fcntl.h>
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    Display *display;
    Window window;
    Atom close_message;
    Atom protocols;
    XImage *image;
    int screen;
    int width, height;
    unsigned long grayscale[256];
    uint8_t frame[KV_WIDTH * KV_HEIGHT];
    bool pressed;
    int press_x, press_y;
} desktop;

struct picture_area {
    int x, y, width, height;
};

static struct picture_area fit_picture(int width, int height)
{
    int fit_width = width < KV_WIDTH * 2 ? width : KV_WIDTH * 2;
    int fit_height = height < KV_HEIGHT * 2 ? height : KV_HEIGHT * 2;
    if (fit_width * KV_HEIGHT > fit_height * KV_WIDTH)
        fit_width = fit_height * KV_WIDTH / KV_HEIGHT;
    else
        fit_height = fit_width * KV_HEIGHT / KV_WIDTH;
    if (fit_width < 1)
        fit_width = 1;
    if (fit_height < 1)
        fit_height = 1;
    return (struct picture_area) {
        .x = (width - fit_width) / 2, .y = (height - fit_height) / 2,
        .width = fit_width, .height = fit_height,
    };
}

static unsigned long gray_component(unsigned int gray, unsigned long mask)
{
    unsigned long unit = mask & (0UL - mask);
    return ((mask / unit * gray + 127) / 255) * unit;
}

static bool present(void)
{
    struct picture_area area = fit_picture(desktop.width, desktop.height);
    if (!desktop.image || desktop.image->width != area.width ||
        desktop.image->height != area.height) {
        if (desktop.image)
            XDestroyImage(desktop.image);
        desktop.image = XCreateImage(desktop.display, DefaultVisual(desktop.display, desktop.screen),
                                    DefaultDepth(desktop.display, desktop.screen), ZPixmap, 0,
                                    NULL, area.width, area.height, 32, 0);
        if (!desktop.image)
            return false;
        desktop.image->data = calloc((size_t)desktop.image->bytes_per_line, area.height);
        if (!desktop.image->data) {
            XDestroyImage(desktop.image);
            desktop.image = NULL;
            return false;
        }
    }

    for (int y = 0; y < area.height; ++y) {
        const uint8_t *row = desktop.frame + (y * KV_HEIGHT / area.height) * KV_WIDTH;
        for (int x = 0; x < area.width; ++x)
            XPutPixel(desktop.image, x, y, desktop.grayscale[row[x * KV_WIDTH / area.width]]);
    }
    XPutImage(desktop.display, desktop.window, DefaultGC(desktop.display, desktop.screen),
              desktop.image, 0, 0, area.x, area.y, area.width, area.height);
    XFlush(desktop.display);
    return true;
}

int kv_desktop_open(void)
{
    desktop.display = XOpenDisplay(NULL);
    if (!desktop.display) {
        fprintf(stderr, "kv-app-desktop: could not open X11 display\n");
        return -1;
    }
    int fd = ConnectionNumber(desktop.display);
    desktop.screen = DefaultScreen(desktop.display);
    Visual *visual = DefaultVisual(desktop.display, desktop.screen);
    if (visual->class != TrueColor) {
        fprintf(stderr, "kv-app-desktop: an X11 TrueColor visual is required\n");
        kv_desktop_close();
        return -1;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) == -1) {
        perror("kv-app-desktop: X11 connection");
        kv_desktop_close();
        return -1;
    }
    for (unsigned int i = 0; i < 256; ++i)
        desktop.grayscale[i] = gray_component(i, visual->red_mask) |
                               gray_component(i, visual->green_mask) |
                               gray_component(i, visual->blue_mask);
    memset(desktop.frame, 255, sizeof(desktop.frame));

    struct picture_area initial = fit_picture(DisplayWidth(desktop.display, desktop.screen) * 4 / 5,
                                              DisplayHeight(desktop.display, desktop.screen) * 4 / 5);
    desktop.width = initial.width;
    desktop.height = initial.height;
    unsigned long black = BlackPixel(desktop.display, desktop.screen);
    desktop.window = XCreateSimpleWindow(desktop.display, RootWindow(desktop.display, desktop.screen),
                                         0, 0, desktop.width, desktop.height, 0, black, black);
    desktop.protocols = XInternAtom(desktop.display, "WM_PROTOCOLS", False);
    desktop.close_message = XInternAtom(desktop.display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(desktop.display, desktop.window, &desktop.close_message, 1);
    XStoreName(desktop.display, desktop.window, "KV App Desktop");
    XSelectInput(desktop.display, desktop.window, ExposureMask | StructureNotifyMask |
                 ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask | FocusChangeMask);
    XMapWindow(desktop.display, desktop.window);
    XFlush(desktop.display);
    return fd;
}

void kv_desktop_close(void)
{
    if (desktop.image)
        XDestroyImage(desktop.image);
    if (desktop.display)
        XCloseDisplay(desktop.display);
    desktop.image = NULL;
    desktop.display = NULL;
}

static bool load_frame(const char *path, int left, int top, int width, int height)
{
    if (left < 0 || top < 0 || width <= 0 || height <= 0 ||
        width > KV_WIDTH - left || height > KV_HEIGHT - top)
        return false;
    png_image png = { .version = PNG_IMAGE_VERSION };
    bool ok = png_image_begin_read_from_file(&png, path) &&
              png.width == (png_uint_32)width && png.height == (png_uint_32)height;
    uint8_t *pixels = ok ? malloc((size_t)width * height) : NULL;
    if (pixels) {
        const png_color white = {255, 255, 255};
        png.format = PNG_FORMAT_GRAY;
        ok = png_image_finish_read(&png, &white, pixels, 0, NULL);
        if (ok) {
            for (int i = 0; i < height; ++i)
                memcpy(desktop.frame + (top + i) * KV_WIDTH + left, pixels + i * width, width);
        }
    } else {
        ok = false;
    }
    png_image_free(&png);
    free(pixels);
    return ok;
}

int kv_desktop_show_png(const char *path, int left, int top, int width, int height)
{
    if (width == KV_WIDTH && height == KV_HEIGHT)
        desktop.pressed = false;
    return load_frame(path, left, top, width, height) && present() ? 0 : -1;
}

static bool picture_point(int window_x, int window_y, int *x, int *y)
{
    struct picture_area area = fit_picture(desktop.width, desktop.height);
    int relative_x = window_x - area.x;
    int relative_y = window_y - area.y;
    if (relative_x < 0 || relative_x >= area.width || relative_y < 0 || relative_y >= area.height)
        return false;
    *x = relative_x * KV_WIDTH / area.width;
    *y = relative_y * KV_HEIGHT / area.height;
    return true;
}

static bool within_tap(int window_x, int window_y)
{
    int x, y;
    return picture_point(window_x, window_y, &x, &y) &&
           abs(x - desktop.press_x) <= KV_TAP_SLOP && abs(y - desktop.press_y) <= KV_TAP_SLOP;
}

bool kv_desktop_has_events(void)
{
    return XEventsQueued(desktop.display, QueuedAlready) > 0;
}

enum kv_desktop_action kv_desktop_next_event(const struct kv_view *view, int *x, int *y,
                                             struct kv_tool_input *tool_input)
{
    while (XPending(desktop.display)) {
        XEvent event;
        XNextEvent(desktop.display, &event);
        switch (event.type) {
        case Expose:
            if (event.xexpose.count == 0 && !present())
                return KV_DESKTOP_ERROR;
            break;
        case ConfigureNotify:
            if (desktop.width == event.xconfigure.width && desktop.height == event.xconfigure.height)
                break;
            desktop.width = event.xconfigure.width;
            desktop.height = event.xconfigure.height;
            desktop.pressed = false;
            XClearWindow(desktop.display, desktop.window);
            if (!present())
                return KV_DESKTOP_ERROR;
            break;
        case FocusOut:
            desktop.pressed = false;
            break;
        case ButtonPress:
            if (event.xbutton.button == Button1)
                desktop.pressed = picture_point(event.xbutton.x, event.xbutton.y,
                                                &desktop.press_x, &desktop.press_y);
            break;
        case MotionNotify:
            if (desktop.pressed && !within_tap(event.xmotion.x, event.xmotion.y))
                desktop.pressed = false;
            break;
        case ButtonRelease:
            if (event.xbutton.button == Button1 && desktop.pressed) {
                desktop.pressed = false;
                if (within_tap(event.xbutton.x, event.xbutton.y)) {
                    *x = desktop.press_x;
                    *y = desktop.press_y;
                    return KV_DESKTOP_TAP;
                }
            }
            break;
        case KeyPress: {
            desktop.pressed = false;
            KeySym key = NoSymbol;
            char text[8];
            int length = XLookupString(&event.xkey, text, sizeof(text), &key, NULL);
            if (view->auth || view->terminal) {
                enum kv_tool_action action;
                if (key == XK_Escape)
                    action = KV_KEY_EXIT;
                else if (key == XK_BackSpace)
                    action = KV_TOOL_CARD_ERASE;
                else if (key == XK_Return || key == XK_KP_Enter)
                    action = KV_KEY_ENTER;
                else if (view->auth && key == XK_Tab)
                    action = KV_TOOL_CARD_FOCUS;
                else if (view->terminal && key == XK_Up)
                    action = KV_KEY_UP;
                else if (view->terminal && key == XK_Down)
                    action = KV_KEY_DOWN;
                else if (view->terminal && key == XK_Prior)
                    action = KV_KEY_PGUP;
                else if (view->terminal && key == XK_Next)
                    action = KV_KEY_PGDN;
                else if (view->terminal && (event.xkey.state & ControlMask) && key == XK_c)
                    action = KV_KEY_INTERRUPT;
                else if (length == 1 && text[0] >= ' ' && text[0] <= '~')
                    action = KV_TOOL_CARD_TYPE;
                else
                    break;
                *tool_input = (struct kv_tool_input){action, action == KV_TOOL_CARD_TYPE ? text[0] :
                                                     action == KV_TOOL_CARD_FOCUS ? !view->auth->active : 0};
                return KV_DESKTOP_TOOL_INPUT;
            }
            if (key == XK_Left || key == XK_Prior)
                return KV_DESKTOP_PREVIOUS;
            if (key == XK_Right || key == XK_Next)
                return KV_DESKTOP_NEXT;
            if (key == XK_Escape)
                return KV_DESKTOP_ESCAPE;
            if (event.xkey.state & ControlMask)
                break;
            if (key == XK_Tab || key == XK_ISO_Left_Tab) {
                int step = event.xkey.state & ShiftMask ? -1 : 1;
                *tool_input = (struct kv_tool_input){KV_TOOL_COUNTDOWN_STEP_FIELD, step};
            } else if (key == XK_Return || key == XK_KP_Enter) {
                *tool_input = (struct kv_tool_input){KV_TOOL_COUNTDOWN_SAVE, 0};
            } else if (key == XK_BackSpace) {
                *tool_input = (struct kv_tool_input){KV_TOOL_COUNTDOWN_ERASE, 0};
            } else if (key == XK_Delete) {
                *tool_input = (struct kv_tool_input){KV_TOOL_COUNTDOWN_CLEAR, 0};
            } else if (length == 1 && text[0] >= '0' && text[0] <= '9') {
                *tool_input = (struct kv_tool_input){KV_TOOL_COUNTDOWN_DIGIT, text[0] - '0'};
            } else {
                break;
            }
            return KV_DESKTOP_TOOL_INPUT;
        }
        case ClientMessage:
            if (event.xclient.message_type == desktop.protocols && event.xclient.format == 32 &&
                (Atom)event.xclient.data.l[0] == desktop.close_message)
                return KV_DESKTOP_CLOSE;
            break;
        case DestroyNotify:
            return KV_DESKTOP_CLOSE;
        }
    }
    return KV_DESKTOP_NONE;
}

/* The desktop process has no Kindle hardware or LIPC services. */
int kv_battery_level(void)
{
    return -1;
}

const char *kv_charge_state(void)
{
    return NULL;
}

void kv_read_device_info(struct kv_device_info *info)
{
    memset(info, 0, sizeof(*info));
    double load[3];
    if (getloadavg(load, 3) == 3)
        snprintf(info->load_average, sizeof(info->load_average), "%.2f/%.2f/%.2f", load[0], load[1], load[2]);
}

int kv_read_device_level(enum kv_setting setting)
{
    (void)setting;
    return -1;
}

void kv_read_wifi(char *buffer, size_t size)
{
    if (size)
        *buffer = 0;
}

bool kv_enable_device(const struct kv_settings *settings)
{
    (void)settings;
    return true;
}

bool kv_set_device_level(enum kv_setting setting, int value, struct kv_settings *settings,
                         int *current_level)
{
    (void)setting;
    (void)value;
    (void)settings;
    *current_level = -1;
    return false;
}
