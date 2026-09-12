#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <linux/usbdevice_fs.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <time.h>
#include <sys/ioctl.h>
#include <unistd.h>

static volatile sig_atomic_t running = 1;
static bool debug_logs = false;
static bool rumble_enabled = false;

#define MAX_FF_EFFECTS 16

static struct ff_effect ff_effects[MAX_FF_EFFECTS];
static bool ff_effect_valid[MAX_FF_EFFECTS];
static int rumble_usbfd = -1;

static void on_signal(int signo)
{
    (void)signo;
    running = 0;
}

static int emit_event(int fd, uint16_t type, uint16_t code, int32_t value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;

    ssize_t written = write(fd, &ev, sizeof(ev));
    if (written == (ssize_t)sizeof(ev))
        return 0;
    if (written < 0)
        fprintf(stderr, "write uinput event failed: %s\n", strerror(errno));
    else
        fprintf(stderr, "short write to uinput: %zd/%zu\n", written, sizeof(ev));
    return -1;
}

static int emit_sync(int fd)
{
    return emit_event(fd, EV_SYN, SYN_REPORT, 0);
}

static int setup_abs(int fd, int code, int min, int max, int flat, int fuzz)
{
    struct uinput_abs_setup abs;
    memset(&abs, 0, sizeof(abs));
    abs.code = code;
    abs.absinfo.minimum = min;
    abs.absinfo.maximum = max;
    abs.absinfo.flat = flat;
    abs.absinfo.fuzz = fuzz;

    if (ioctl(fd, UI_SET_ABSBIT, code) < 0)
        return -1;
    return ioctl(fd, UI_ABS_SETUP, &abs);
}

static int create_uinput_device(void)
{
    int flags = rumble_enabled ? O_RDWR : O_WRONLY;
    int fd = open("/dev/uinput", flags | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/uinput");
        return -1;
    }

    if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_ABS) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_SYN) < 0) {
        perror("uinput evbits");
        close(fd);
        return -1;
    }

    int buttons[] = {
        BTN_SOUTH, BTN_EAST, BTN_WEST, BTN_NORTH,
        BTN_TL, BTN_TR, BTN_SELECT, BTN_START,
        BTN_MODE, BTN_THUMBL, BTN_THUMBR
    };

    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        if (ioctl(fd, UI_SET_KEYBIT, buttons[i]) < 0) {
            perror("uinput keybit");
            close(fd);
            return -1;
        }
    }

    if (setup_abs(fd, ABS_X, -32768, 32767, 4096, 128) < 0 ||
        setup_abs(fd, ABS_Y, -32768, 32767, 4096, 128) < 0 ||
        setup_abs(fd, ABS_RX, -32768, 32767, 4096, 128) < 0 ||
        setup_abs(fd, ABS_RY, -32768, 32767, 4096, 128) < 0 ||
        setup_abs(fd, ABS_Z, 0, 255, 0, 0) < 0 ||
        setup_abs(fd, ABS_RZ, 0, 255, 0, 0) < 0 ||
        setup_abs(fd, ABS_HAT0X, -1, 1, 0, 0) < 0 ||
        setup_abs(fd, ABS_HAT0Y, -1, 1, 0, 0) < 0) {
        perror("uinput abs setup");
        close(fd);
        return -1;
    }

    if (rumble_enabled) {
        if (ioctl(fd, UI_SET_EVBIT, EV_FF) < 0 ||
            ioctl(fd, UI_SET_FFBIT, FF_RUMBLE) < 0) {
            perror("uinput ff setup");
            close(fd);
            return -1;
        }
    }

    struct uinput_setup usetup;
    memset(&usetup, 0, sizeof(usetup));
    snprintf(usetup.name, sizeof(usetup.name), "Redragon Harrow Pro");
    usetup.id.bustype = BUS_VIRTUAL;
    usetup.id.vendor = 0xfeed;
    usetup.id.product = 0x5750;
    usetup.id.version = 0x0105;
    usetup.ff_effects_max = rumble_enabled ? MAX_FF_EFFECTS : 0;

    if (ioctl(fd, UI_DEV_SETUP, &usetup) < 0 ||
        ioctl(fd, UI_DEV_CREATE) < 0) {
        perror("uinput create");
        close(fd);
        return -1;
    }

    sleep(1);
    return fd;
}

static int claim_interface(int fd, unsigned int iface)
{
    if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &iface) == 0)
        return 0;
    if (errno == EBUSY) {
        struct usbdevfs_disconnect_claim claim;
        memset(&claim, 0, sizeof(claim));
        claim.interface = iface;
        claim.flags = USBDEVFS_DISCONNECT_CLAIM_IF_DRIVER;
        snprintf(claim.driver, sizeof(claim.driver), "usbhid");
        if (ioctl(fd, USBDEVFS_DISCONNECT_CLAIM, &claim) == 0)
            return 0;
    }
    fprintf(stderr, "claim iface %u failed: %s\n", iface, strerror(errno));
    return -1;
}

static int clear_halt(int fd, unsigned int ep)
{
    if (ioctl(fd, USBDEVFS_CLEAR_HALT, &ep) < 0) {
        fprintf(stderr, "clear halt ep 0x%02x failed: %s\n", ep, strerror(errno));
        return -1;
    }
    return 0;
}

static int axis8(uint8_t value)
{
    return ((int)value * 257) - 32768;
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((uint64_t)ts.tv_sec * 1000) + ((uint64_t)ts.tv_nsec / 1000000);
}

struct mapped_report {
    int keys[15];
    int hat_x;
    int hat_y;
    int axes[6];
};

static const int btn_codes[15] = {
    BTN_SOUTH,       /* b0: A */
    BTN_EAST,        /* b1: B */
    0,               /* b2: system/ignored */
    BTN_NORTH,       /* b3: Y */
    BTN_WEST,        /* b4: X */
    0,               /* b5: system/ignored */
    BTN_TL,          /* b6: LB */
    BTN_TR,          /* b7: RB */
    0,               /* b8: LT is analog r7 */
    0,               /* b9: RT is analog r8 */
    BTN_SELECT,      /* b10: left menu/select button */
    BTN_START,       /* b11: right menu/start button */
    BTN_MODE,        /* b12: Xbox/Home button */
    BTN_THUMBL,      /* b13: left stick click */
    BTN_THUMBR       /* b14: right stick click */
};

static const char *btn_labels[15] = {
    "A", "B", "b2/system", "Y", "X", "b5/system",
    "LB", "RB", "LT-bit", "RT-bit", "Select", "Start",
    "Home", "L3", "R3"
};

static const char *btn_code_names[15] = {
    "BTN_SOUTH", "BTN_EAST", NULL, "BTN_NORTH", "BTN_WEST", NULL,
    "BTN_TL", "BTN_TR", NULL, NULL, "BTN_SELECT", "BTN_START",
    "BTN_MODE", "BTN_THUMBL", "BTN_THUMBR"
};

static void dump_report(const uint8_t r[9], const uint8_t prev[9])
{
    uint16_t buttons = (uint16_t)r[0] | ((uint16_t)r[1] << 8);
    uint16_t old_buttons = (uint16_t)prev[0] | ((uint16_t)prev[1] << 8);
    uint16_t changed = buttons ^ old_buttons;

    printf("raw:");
    for (int i = 0; i < 9; i++)
        printf(" %02x", r[i]);
    printf(" | buttons=0x%04x", buttons);

    if (changed) {
        printf(" changed:");
        for (int i = 0; i < 15; i++) {
            if (changed & (1u << i))
                printf(" b%d=%d", i, (buttons >> i) & 1);
        }
    }

    if ((r[2] & 0x0f) != (prev[2] & 0x0f))
        printf(" hat=%u", r[2] & 0x0f);

    for (int i = 3; i < 9; i++) {
        if (r[i] != prev[i])
            printf(" r%d=%u", i, r[i]);
    }

    printf("\n");
    fflush(stdout);
}

static void dump_bytes(uint8_t ep, const uint8_t *r, int len)
{
    printf("ep%02x raw:", ep);
    for (int i = 0; i < len; i++)
        printf(" %02x", r[i]);
    printf("\n");
    fflush(stdout);
}

static int read_endpoint(int usbfd, uint8_t ep, uint8_t *buf, int len, int timeout_ms)
{
    struct usbdevfs_bulktransfer t;
    memset(&t, 0, sizeof(t));
    memset(buf, 0, len);
    t.ep = ep;
    t.len = len;
    t.timeout = timeout_ms;
    t.data = buf;

    int rc = ioctl(usbfd, USBDEVFS_BULK, &t);
    if (rc < 0 && errno == ETIMEDOUT)
        return 0;
    return rc;
}

static void log_ff_effect(const char *prefix, const struct ff_effect *effect)
{
    if (effect->type == FF_RUMBLE) {
        printf("%s id=%d strong=%u weak=%u length=%u delay=%u\n",
               prefix,
               effect->id,
               effect->u.rumble.strong_magnitude,
               effect->u.rumble.weak_magnitude,
               effect->replay.length,
               effect->replay.delay);
    } else {
        printf("%s id=%d type=0x%04x length=%u delay=%u\n",
               prefix,
               effect->id,
               effect->type,
               effect->replay.length,
               effect->replay.delay);
    }
    fflush(stdout);
}

static void handle_ff_upload(int ufd, int request_id)
{
    struct uinput_ff_upload upload;
    memset(&upload, 0, sizeof(upload));
    upload.request_id = (uint32_t)request_id;

    if (ioctl(ufd, UI_BEGIN_FF_UPLOAD, &upload) < 0) {
        fprintf(stderr, "UI_BEGIN_FF_UPLOAD failed: %s\n", strerror(errno));
        return;
    }

    if (upload.effect.type != FF_RUMBLE) {
        upload.retval = -EINVAL;
    } else if (upload.effect.id < 0 || upload.effect.id >= MAX_FF_EFFECTS) {
        upload.retval = -ENOSPC;
    } else {
        ff_effects[upload.effect.id] = upload.effect;
        ff_effect_valid[upload.effect.id] = true;
        upload.retval = 0;
        log_ff_effect("ff upload", &upload.effect);
    }

    if (ioctl(ufd, UI_END_FF_UPLOAD, &upload) < 0)
        fprintf(stderr, "UI_END_FF_UPLOAD failed: %s\n", strerror(errno));
}

static void handle_ff_erase(int ufd, int request_id)
{
    struct uinput_ff_erase erase;
    memset(&erase, 0, sizeof(erase));
    erase.request_id = (uint32_t)request_id;

    if (ioctl(ufd, UI_BEGIN_FF_ERASE, &erase) < 0) {
        fprintf(stderr, "UI_BEGIN_FF_ERASE failed: %s\n", strerror(errno));
        return;
    }

    if (erase.effect_id < MAX_FF_EFFECTS)
        ff_effect_valid[erase.effect_id] = false;
    erase.retval = 0;

    printf("ff erase id=%u\n", erase.effect_id);
    fflush(stdout);

    if (ioctl(ufd, UI_END_FF_ERASE, &erase) < 0)
        fprintf(stderr, "UI_END_FF_ERASE failed: %s\n", strerror(errno));
}

static int send_physical_rumble(uint16_t strong, uint16_t weak)
{
    if (rumble_usbfd < 0)
        return -1;

    uint8_t strong8 = strong >= 0x7fff ? 0xff : (uint8_t)((strong * 255u) / 0x7fff);
    uint8_t weak8 = weak >= 0x7fff ? 0xff : (uint8_t)((weak * 255u) / 0x7fff);
    uint8_t report[8] = {
        0x00, 0x08, 0x00,
        strong8,
        weak8,
        0x00, 0x00, 0x00
    };
    struct usbdevfs_bulktransfer bulk;
    memset(&bulk, 0, sizeof(bulk));
    bulk.ep = 0x02;
    bulk.len = sizeof(report);
    bulk.timeout = 100;
    bulk.data = report;

    int rc = ioctl(rumble_usbfd, USBDEVFS_BULK, &bulk);
    if (rc < 0) {
        fprintf(stderr, "rumble ep02 write failed: %s\n", strerror(errno));
        return -1;
    }
    if (rc != (int)sizeof(report)) {
        fprintf(stderr, "short rumble ep02 write: %d/%zu\n", rc, sizeof(report));
        return -1;
    }
    return 0;
}

static void handle_uinput_events(int ufd)
{
    for (;;) {
        struct input_event ev;
        ssize_t n = read(ufd, &ev, sizeof(ev));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return;
            fprintf(stderr, "read uinput failed: %s\n", strerror(errno));
            return;
        }
        if (n == 0)
            return;
        if (n != (ssize_t)sizeof(ev)) {
            fprintf(stderr, "short read from uinput: %zd/%zu\n", n, sizeof(ev));
            return;
        }

        if (ev.type == EV_UINPUT && ev.code == UI_FF_UPLOAD) {
            handle_ff_upload(ufd, ev.value);
        } else if (ev.type == EV_UINPUT && ev.code == UI_FF_ERASE) {
            handle_ff_erase(ufd, ev.value);
        } else if (ev.type == EV_FF) {
            if (ev.code < MAX_FF_EFFECTS && ff_effect_valid[ev.code]) {
                struct ff_effect *effect = &ff_effects[ev.code];
                log_ff_effect(ev.value ? "ff play" : "ff stop", effect);
                if (ev.value) {
                    send_physical_rumble(effect->u.rumble.strong_magnitude,
                                         effect->u.rumble.weak_magnitude);
                } else {
                    send_physical_rumble(0, 0);
                }
            } else {
                printf("ff event id=%u value=%d\n", ev.code, ev.value);
                fflush(stdout);
                if (!ev.value)
                    send_physical_rumble(0, 0);
            }
        }
    }
}

static void emit_report(int ufd, const uint8_t r[9])
{
    const uint64_t select_max_hold_ms = 180;
    uint64_t now_ms = monotonic_ms();
    uint16_t raw_buttons = (uint16_t)r[0] | ((uint16_t)r[1] << 8);
    uint16_t buttons = raw_buttons;
    bool system_button = buttons & ((1u << 2) | (1u << 5));
    if (system_button)
        buttons = 0;
    bool raw_select = raw_buttons & (1u << 10);

    static bool have_prev_raw = false;
    static uint16_t prev_raw_buttons = 0;
    static uint64_t raw_down_ms[15];
    static uint64_t select_down_ms = 0;
    static bool select_capped = false;
    uint16_t raw_changed = raw_buttons ^ prev_raw_buttons;

    if (!have_prev_raw) {
        for (int i = 0; i < 15; i++) {
            if (raw_buttons & (1u << i))
                raw_down_ms[i] = now_ms;
        }
        if (raw_select)
            select_down_ms = now_ms;
    } else if (raw_changed) {
        for (int i = 0; i < 15; i++) {
            if (!(raw_changed & (1u << i)))
                continue;

            bool down = raw_buttons & (1u << i);
            if (down)
                raw_down_ms[i] = now_ms;

            if (debug_logs) {
                printf("[%llu ms] raw %-9s %s",
                       (unsigned long long)now_ms,
                       btn_labels[i],
                       down ? "down" : "up");
                if (!down)
                    printf(" after %llu ms",
                           (unsigned long long)(now_ms - raw_down_ms[i]));
                if ((1u << i) & ((1u << 2) | (1u << 5)))
                    printf(" -> swallowing virtual report");
                else if (!btn_codes[i])
                    printf(" -> ignored as button");
                printf("\n");
            }

            if (i == 10) {
                if (down) {
                    select_down_ms = now_ms;
                    select_capped = false;
                } else {
                    select_capped = false;
                }
            }
        }
        if (debug_logs)
            fflush(stdout);
    }

    prev_raw_buttons = raw_buttons;
    have_prev_raw = true;

    uint8_t hat = system_button ? 0x0f : (r[2] & 0x0f);
    int hx = 0, hy = 0;
    switch (hat) {
    case 0: hy = -1; break;
    case 1: hx = 1; hy = -1; break;
    case 2: hx = 1; break;
    case 3: hx = 1; hy = 1; break;
    case 4: hy = 1; break;
    case 5: hx = -1; hy = 1; break;
    case 6: hx = -1; break;
    case 7: hx = -1; hy = -1; break;
    default: break;
    }

    struct mapped_report cur;
    memset(&cur, 0, sizeof(cur));
    for (size_t i = 0; i < sizeof(btn_codes) / sizeof(btn_codes[0]); i++)
        cur.keys[i] = (buttons >> i) & 1;
    cur.hat_x = hx;
    cur.hat_y = hy;
    cur.axes[0] = axis8(r[3]);
    cur.axes[1] = axis8(r[4]);
    cur.axes[2] = axis8(r[5]);
    cur.axes[3] = axis8(r[6]);
    cur.axes[4] = r[7];
    cur.axes[5] = r[8];

    static bool have_prev = false;
    static struct mapped_report prev;

    if (raw_select && now_ms - select_down_ms > select_max_hold_ms) {
        cur.keys[10] = 0;
        if (!select_capped) {
            if (debug_logs) {
                printf("[%llu ms] cap  %-9s forcing virtual up after %llu ms\n",
                       (unsigned long long)now_ms,
                       btn_labels[10],
                       (unsigned long long)(now_ms - select_down_ms));
                fflush(stdout);
            }
            select_capped = true;
        }
    }

    bool changed = !have_prev || memcmp(&cur, &prev, sizeof(cur)) != 0;
    if (!changed)
        return;

    for (size_t i = 0; i < sizeof(btn_codes) / sizeof(btn_codes[0]); i++) {
        if (!btn_codes[i])
            continue;
        if (!have_prev || cur.keys[i] != prev.keys[i]) {
            if (debug_logs) {
                printf("[%llu ms] emit %-9s %-4s %s\n",
                       (unsigned long long)now_ms,
                       btn_labels[i],
                       cur.keys[i] ? "down" : "up",
                       btn_code_names[i]);
            }
            emit_event(ufd, EV_KEY, btn_codes[i], cur.keys[i]);
        }
    }
    if (debug_logs)
        fflush(stdout);

    if (!have_prev || cur.hat_x != prev.hat_x)
        emit_event(ufd, EV_ABS, ABS_HAT0X, cur.hat_x);
    if (!have_prev || cur.hat_y != prev.hat_y)
        emit_event(ufd, EV_ABS, ABS_HAT0Y, cur.hat_y);

    static const int axis_codes[6] = { ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ };
    for (size_t i = 0; i < sizeof(axis_codes) / sizeof(axis_codes[0]); i++) {
        if (!have_prev || cur.axes[i] != prev.axes[i])
            emit_event(ufd, EV_ABS, axis_codes[i], cur.axes[i]);
    }

    emit_sync(ufd);
    prev = cur;
    have_prev = true;
}

static bool has_prefix(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

int main(int argc, char **argv)
{
    bool dump_only = false;
    const char *path = NULL;
    uint8_t in_ep = 0x81;
    uint8_t secondary_ep = 0;
    bool have_secondary = true;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump") == 0) {
            dump_only = true;
        } else if (strcmp(argv[i], "--debug") == 0) {
            debug_logs = true;
        } else if (strcmp(argv[i], "--rumble") == 0 ||
                   strcmp(argv[i], "--rumble-debug") == 0) {
            rumble_enabled = true;
        } else if (strcmp(argv[i], "--no-secondary") == 0) {
            have_secondary = false;
        } else if (has_prefix(argv[i], "--in-ep=")) {
            in_ep = (uint8_t)strtoul(argv[i] + 8, NULL, 0);
        } else if (has_prefix(argv[i], "--secondary-ep=")) {
            secondary_ep = (uint8_t)strtoul(argv[i] + 15, NULL, 0);
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            fprintf(stderr, "usage: %s [--debug] [--rumble] [--dump] [--in-ep=0x82] "
                            "[--secondary-ep=0x83] [--no-secondary] /dev/bus/usb/BBB/DDD\n", argv[0]);
            return 0;
        } else if (!path) {
            path = argv[i];
        } else {
            fprintf(stderr, "usage: %s [--debug] [--rumble] [--dump] [--in-ep=0x82] "
                            "[--secondary-ep=0x83] [--no-secondary] /dev/bus/usb/BBB/DDD\n", argv[0]);
            return 2;
        }
    }

    if (!path || (dump_only && rumble_enabled) || (have_secondary && secondary_ep == 0)) {
        fprintf(stderr, "usage: %s [--debug] [--rumble] [--dump] [--in-ep=0x82] "
                        "[--secondary-ep=0x83] [--no-secondary] /dev/bus/usb/BBB/DDD\n", argv[0]);
        return 2;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    int usbfd = open(path, O_RDWR);
    if (usbfd < 0) {
        perror("open usb device");
        return 1;
    }

    unsigned int cfg = 1;
    if (ioctl(usbfd, USBDEVFS_SETCONFIGURATION, &cfg) < 0 && errno != EBUSY)
        fprintf(stderr, "set configuration failed: %s\n", strerror(errno));

    if (claim_interface(usbfd, 0) < 0) {
        close(usbfd);
        return 1;
    }
    if (have_secondary) {
        if (claim_interface(usbfd, 1) < 0) {
            fprintf(stderr, "secondary interface 1 unavailable; continuing with interface 0 only\n");
        }
    }

    int ufd = -1;
    uint8_t prev[9];
    uint8_t prev_ep83[64];
    memset(prev, 0xff, sizeof(prev));
    memset(prev_ep83, 0xff, sizeof(prev_ep83));

    if (!dump_only) {
        if (rumble_enabled)
            rumble_usbfd = usbfd;
        ufd = create_uinput_device();
        if (ufd < 0) {
            close(usbfd);
            return 1;
        }
        printf("virtual Harrow Pro gamepad active; press Ctrl+C to stop\n");
        if (rumble_enabled)
            printf("rumble active; forwarding FF_RUMBLE requests to ep02\n");
    } else {
        printf("dumping changed raw reports from ep%02x", in_ep);
        if (have_secondary)
            printf("/ep%02x", secondary_ep);
        printf("; press one control at a time, Ctrl+C to stop\n");
    }

    while (running) {
        uint8_t buf[64];
        if (rumble_enabled)
            handle_uinput_events(ufd);

        int rc = read_endpoint(usbfd, in_ep, buf, sizeof(buf), 20);
        if (rc < 0) {
            if (errno == EPROTO || errno == EPIPE) {
                fprintf(stderr, "read ep%02x got %s; clearing halt and continuing\n",
                        in_ep, strerror(errno));
                clear_halt(usbfd, in_ep);
                continue;
            }
            fprintf(stderr, "read ep%02x failed: %s\n", in_ep, strerror(errno));
            break;
        }
        if (rc > (int)sizeof(buf)) {
            fprintf(stderr, "read ep%02x returned impossible length %d\n", in_ep, rc);
            break;
        }
        if (rc >= 9) {
            if (dump_only) {
                if (memcmp(buf, prev, sizeof(prev)) != 0) {
                    dump_report(buf, prev);
                    memcpy(prev, buf, sizeof(prev));
                }
            } else {
                emit_report(ufd, buf);
            }
        }

        if (!have_secondary)
            continue;

        rc = read_endpoint(usbfd, secondary_ep, buf, sizeof(buf), dump_only ? 20 : 1);
        if (rc < 0) {
            if (errno == EPROTO || errno == EPIPE) {
                fprintf(stderr, "read ep%02x got %s; clearing halt and continuing\n",
                        secondary_ep, strerror(errno));
                clear_halt(usbfd, secondary_ep);
                continue;
            }
            fprintf(stderr, "read ep%02x failed: %s\n", secondary_ep, strerror(errno));
            break;
        }
        if (rc > (int)sizeof(buf)) {
            fprintf(stderr, "read ep%02x returned impossible length %d\n", secondary_ep, rc);
            break;
        }
        if (dump_only && rc > 0 && memcmp(buf, prev_ep83, (size_t)rc) != 0) {
            dump_bytes(secondary_ep, buf, rc);
            memcpy(prev_ep83, buf, (size_t)rc);
        }
    }

    if (ufd >= 0) {
        if (rumble_enabled)
            send_physical_rumble(0, 0);
        ioctl(ufd, UI_DEV_DESTROY);
        close(ufd);
    }
    close(usbfd);
    return 0;
}
