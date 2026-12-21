/*
 * rastertowhtspl - CUPS raster to TSPL2 filter for the Westinghouse WHTP203e.
 *
 * Clean-room implementation of docs/SPEC.md. Writes only to stdout/stderr.
 *
 * SPDX-License-Identifier: MIT
 */

#include <cups/cups.h>
#include <cups/ppd.h>
#include <cups/raster.h>
#include <cups/sidechannel.h>

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

/* Job options resolved from the PPD (SPEC section 3). */
typedef struct {
    const char *page_size;
    const char *media_method;
    const char *paper_type;
    int gaps_height;
    const char *post_action;
    const char *origin;
    int halftone;
    int mirror;
    int negative;
    const char *print_speed;
    int darkness;
    int brightness;
} job_options_t;

/* HalftoneType choices, in the order of the HT_* algorithms below. */
static const char *const halftone_names[] = {
    "None", "FloydSteinberg", "Ordered", "Burkes",
    "Stucki", "JarvisJudiceNinke", "Sierra", "StevensonArce",
};

enum {
    HT_THRESHOLD, HT_FLOYD_STEINBERG, HT_ORDERED4, HT_BURKES,
    HT_STUCKI, HT_JJN, HT_SIERRA, HT_STEVENSON_ARCE,
    HT_COUNT
};

typedef struct { int dx, dy, c; } kernel_tap_t;

typedef struct {
    const kernel_tap_t *taps;
    int ntaps;
    int divisor;
} kernel_t;

static const kernel_tap_t floyd_steinberg_taps[] = {
    {1, 0, 7},
    {-1, 1, 3}, {0, 1, 5}, {1, 1, 1},
};
static const kernel_tap_t burkes_taps[] = {
    {1, 0, 8}, {2, 0, 4},
    {-2, 1, 2}, {-1, 1, 4}, {0, 1, 8}, {1, 1, 4}, {2, 1, 2},
};
static const kernel_tap_t stucki_taps[] = {
    {1, 0, 8}, {2, 0, 4},
    {-2, 1, 2}, {-1, 1, 4}, {0, 1, 8}, {1, 1, 4}, {2, 1, 2},
    {-2, 2, 1}, {-1, 2, 2}, {0, 2, 4}, {1, 2, 2}, {2, 2, 1},
};
static const kernel_tap_t jjn_taps[] = {
    {1, 0, 7}, {2, 0, 5},
    {-2, 1, 3}, {-1, 1, 5}, {0, 1, 7}, {1, 1, 5}, {2, 1, 3},
    {-2, 2, 1}, {-1, 2, 3}, {0, 2, 5}, {1, 2, 3}, {2, 2, 1},
};
static const kernel_tap_t sierra_taps[] = {
    {1, 0, 5}, {2, 0, 3},
    {-2, 1, 2}, {-1, 1, 4}, {0, 1, 5}, {1, 1, 4}, {2, 1, 2},
    {-1, 2, 2}, {0, 2, 3}, {1, 2, 2},
};
static const kernel_tap_t stevenson_arce_taps[] = {
    {2, 0, 32},
    {-3, 1, 12}, {-1, 1, 26}, {1, 1, 30}, {3, 1, 16},
    {-2, 2, 12}, {0, 2, 26}, {2, 2, 12},
    {-3, 3, 5}, {-1, 3, 12}, {1, 3, 12}, {3, 3, 5},
};

#define KERNEL(t, s) { t, (int)(sizeof(t) / sizeof(t[0])), s }

static const kernel_t diffusion_kernels[HT_COUNT] = {
    [HT_FLOYD_STEINBERG] = KERNEL(floyd_steinberg_taps, 16),
    [HT_BURKES] = KERNEL(burkes_taps, 32),
    [HT_STUCKI] = KERNEL(stucki_taps, 42),
    [HT_JJN] = KERNEL(jjn_taps, 48),
    [HT_SIERRA] = KERNEL(sierra_taps, 32),
    [HT_STEVENSON_ARCE] = KERNEL(stevenson_arce_taps, 200),
};

static const unsigned char ordered4[4][4] = {
    {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5},
};

static const char *marked_choice(ppd_file_t *ppd, const char *keyword)
{
    ppd_choice_t *choice = ppd ? ppdFindMarkedChoice(ppd, keyword) : NULL;
    return choice ? choice->choice : "";
}

static int parse_bool(const char *value)
{
    if (!strcasecmp(value, "true") || !strcasecmp(value, "yes"))
        return 1;
    if (!strcasecmp(value, "false") || !strcasecmp(value, "no"))
        return 0;
    return atoi(value) != 0;
}

static int halftone_index(const char *value)
{
    for (int i = 0; i < HT_COUNT; i++)
        if (!strcmp(value, halftone_names[i]))
            return i;
    return HT_THRESHOLD;
}

static void resolve_options(ppd_file_t *ppd, job_options_t *o)
{
    o->page_size = marked_choice(ppd, "PageSize");
    o->media_method = marked_choice(ppd, "MediaMethod");
    o->paper_type = marked_choice(ppd, "PaperType");
    o->gaps_height = atoi(marked_choice(ppd, "GapsHeight"));
    o->post_action = marked_choice(ppd, "PostAction");
    o->origin = marked_choice(ppd, "Origin");
    o->halftone = halftone_index(marked_choice(ppd, "HalftoneType"));
    o->mirror = parse_bool(marked_choice(ppd, "MirrorImage"));
    o->negative = parse_bool(marked_choice(ppd, "NegativeImage"));
    o->print_speed = marked_choice(ppd, "PrintSpeed");
    o->darkness = atoi(marked_choice(ppd, "Darkness"));
    o->brightness = atoi(marked_choice(ppd, "Brightness"));
}

/* SPEC section 6. */
static void write_page_setup(FILE *out, const cups_page_header2_t *h, const job_options_t *o)
{
    float w = (float)(h->cupsWidth * 25.4 / h->HWResolution[0]);
    float l = (float)(h->cupsHeight * 25.4 / h->HWResolution[1]);
    float g = (float)o->gaps_height;

    fprintf(out, "SIZE %.1f mm, %.1f mm\r\n", w, l);

    /* A 0 mm gap or mark keeps the printer's setting (see main) instead of selecting continuous media. */
    if (strstr(o->paper_type, "Normal"))
        ;
    else if (strstr(o->paper_type, "Continue"))
        fputs("GAP 0, 0\r\n", out);
    else if (g <= 1e-6)
        ;
    else if (strstr(o->paper_type, "LabelGaps"))
        fprintf(out, "GAP %.1f mm, %.1f mm\r\n", g, 0.0);
    else if (strstr(o->paper_type, "LabelMark"))
        fprintf(out, "BLINE %.1f mm, %.1f mm\r\n", g, 0.0);

    fputs("REFERENCE 0,0\r\n", out);
    fputs(strstr(o->origin, "Rotation180") ? "DIRECTION 1,0\r\n" : "DIRECTION 0,0\r\n", out);

    if (!strstr(o->print_speed, "Normal") && atof(o->print_speed) > 1e-15)
        fprintf(out, "SPEED %s\r\n", o->print_speed);
    fprintf(out, "DENSITY %d\r\n", o->darkness);

    if (strstr(o->media_method, "Direct"))
        fputs("SET RIBBON OFF\r\n", out);
    else if (strstr(o->media_method, "Transfer"))
        fputs("SET RIBBON ON\r\n", out);

    fputs("OFFSET 0.0 mm\r\n", out);

    const char *a = o->post_action;
    if (strstr(a, "Normal") || strstr(a, "None"))
        fputs("SET TEAR OFF\r\nSET PEEL OFF\r\nSET CUTTER OFF\r\n", out);
    else if (strstr(a, "TearOff"))
        fputs("SET TEAR ON\r\nSET PEEL OFF\r\nSET CUTTER OFF\r\n", out);
    else if (strstr(a, "PeelOff"))
        fputs("SET TEAR OFF\r\nSET PEEL ON\r\nSET CUTTER OFF\r\n", out);
    else if (strstr(a, "Cut"))
        fputs("SET TEAR OFF\r\nSET PEEL OFF\r\nSET CUTTER ON\r\n", out);
}

static inline int clamp255(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

/*
 * SPEC 5.1-5.3: turn the page into q values (0/1) in place in work[W*H].
 * pix holds the raster rows with the given stride.
 */
static void render(unsigned char *work, const unsigned char *pix, unsigned W, unsigned H,
                   unsigned stride, const job_options_t *o)
{
    int off = o->brightness * 128 / 100;

    for (unsigned y = 0; y < H; y++) {
        const unsigned char *src = pix + (size_t)y * stride;
        unsigned char *dst = work + (size_t)y * W;
        for (unsigned x = 0; x < W; x++) {
            int v = src[o->mirror ? W - 1 - x : x];
            dst[x] = (unsigned char)(off ? clamp255(v - off) : v);
        }
    }

    const kernel_t *k = &diffusion_kernels[o->halftone];
    switch (o->halftone) {
    case HT_THRESHOLD:
        for (size_t i = 0, n = (size_t)W * H; i < n; i++)
            work[i] = work[i] > 128;
        break;
    case HT_ORDERED4:
        for (unsigned y = 0; y < H; y++) {
            unsigned char *row = work + (size_t)y * W;
            for (unsigned x = 0; x < W; x++) {
                int d = row[x] * 16 / 255;
                row[x] = (unsigned char)(d / 16 + (ordered4[y & 3][x & 3] < d % 16));
            }
        }
        break;
    default:
        for (unsigned y = 0; y < H; y++) {
            for (unsigned x = 0; x < W; x++) {
                unsigned char *p = work + (size_t)y * W + x;
                int err;
                if (*p > 128) {
                    err = *p - 255;
                    *p = 1;
                } else {
                    err = *p;
                    *p = 0;
                }
                if (!err)
                    continue;
                for (int t = 0; t < k->ntaps; t++) {
                    long tx = (long)x + k->taps[t].dx;
                    unsigned ty = y + (unsigned)k->taps[t].dy;
                    if (tx < 0 || tx >= (long)W || ty >= H)
                        continue;
                    unsigned char *q = work + (size_t)ty * W + (size_t)tx;
                    *q = (unsigned char)clamp255(*q + err * k->taps[t].c / k->divisor);
                }
            }
        }
        break;
    }
}

/* SPEC 5.4: pack q values MSB-first, 1-padded, into out (wb*H bytes). */
static void pack(unsigned char *out, const unsigned char *q, unsigned W, unsigned H, int negative)
{
    unsigned wb = (W + 7) / 8;
    unsigned char inv = negative ? 1 : 0;

    for (unsigned y = 0; y < H; y++) {
        const unsigned char *row = q + (size_t)y * W;
        unsigned char *dst = out + (size_t)y * wb;
        memset(dst, 0xFF, wb);
        for (unsigned x = 0; x < W; x++)
            if (!((row[x] == 0) ^ inv))
                dst[x >> 3] &= (unsigned char)~(0x80u >> (x & 7));
    }
}

/*
 * Printer status. The firmware ignores the TSPL status query (ESC !?) but
 * answers the ZPL host status query ~HS with three <STX>...<ETX> strings:
 *   1: comm,paper-out,pause,label-length,...
 *   2: function,unused,head-up,ribbon-out,...
 *   3: password,static-ram
 */
enum {
    ST_MEDIA_EMPTY = 1 << 0,
    ST_HEAD_OPEN = 1 << 1,
    ST_RIBBON_EMPTY = 1 << 2,
};

static const struct {
    unsigned flag;
    const char *reason;
    const char *message;
} status_reasons[] = {
    {ST_MEDIA_EMPTY, "media-empty-error", "out of labels"},
    {ST_HEAD_OPEN, "cover-open-error", "print head open"},
    {ST_RIBBON_EMPTY, "marker-supply-empty-error", "out of ribbon"},
};

#define STATUS_TIMEOUT 2.0 /* seconds to wait for a ~HS reply */

/* True when the backend can carry printer replies back to the filter. */
static int status_supported(void)
{
    char data[1];
    int len = sizeof(data);

    return cupsSideChannelDoRequest(CUPS_SC_CMD_GET_BIDI, data, &len, 1.0) == CUPS_SC_STATUS_OK &&
           len == 1 && data[0] == CUPS_SC_BIDI_SUPPORTED;
}

static double now(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Returns the n-th (0-based) comma-separated field of an <STX>...<ETX> string, or -1. */
static int hs_field(const char *s, int n)
{
    for (; n > 0 && *s != '\x03'; s++)
        if (*s == ',')
            n--;
    return n == 0 && *s >= '0' && *s <= '9' ? atoi(s) : -1;
}

/* Number of fields in the complete <STX>...<ETX> frame at s, or 0 if it isn't complete. */
static int hs_frame_fields(const char *s, const char *end)
{
    int fields = 1;
    for (s++; s < end; s++) {
        if (*s == '\x03')
            return fields;
        if (*s == '\x02')
            return 0;
        fields += *s == ',';
    }
    return 0;
}

/*
 * Finds string 1 (12 fields) directly followed by string 2 (11 fields).
 * Matching by shape skips the tail of an earlier reply that arrives late.
 */
static int hs_find(const char *buf, size_t n, const char **s1, const char **s2)
{
    const char *end = buf + n, *prev = NULL;
    int prev_fields = 0;

    for (const char *p = buf; (p = memchr(p, '\x02', (size_t)(end - p))) != NULL; p++) {
        int fields = hs_frame_fields(p, end);
        if (prev_fields == 12 && fields == 11) {
            *s1 = prev;
            *s2 = p;
            return 1;
        }
        prev = p;
        prev_fields = fields;
    }
    return 0;
}

/* Sends ~HS and parses the reply into ST_* flags. Returns 0 when no usable reply arrives. */
static int query_status(unsigned *flags)
{
    char buf[512];
    size_t n = 0;

    while (cupsBackChannelRead(buf, sizeof(buf), 0.0) > 0)
        ; /* drop stale replies */

    fputs("~HS\r\n", stdout);
    fflush(stdout);

    const char *s1, *s2;
    double deadline = now() + STATUS_TIMEOUT;
    while (!hs_find(buf, n, &s1, &s2)) {
        double left = deadline - now();
        ssize_t r = left > 0 && n < sizeof(buf) ? cupsBackChannelRead(buf + n, sizeof(buf) - n, left) : -1;
        if (r <= 0)
            return 0;
        n += (size_t)r;
    }

    int paper_out = hs_field(s1 + 1, 1), head_up = hs_field(s2 + 1, 2), ribbon_out = hs_field(s2 + 1, 3);
    if (paper_out < 0 || head_up < 0 || ribbon_out < 0)
        return 0;

    *flags = (paper_out ? ST_MEDIA_EMPTY : 0) | (head_up ? ST_HEAD_OPEN : 0) | (ribbon_out ? ST_RIBBON_EMPTY : 0);
    return 1;
}

/* Queries the printer and sets or clears the matching printer-state-reasons. */
static void report_status(void)
{
    unsigned flags;

    if (!query_status(&flags)) {
        fputs("DEBUG: No status reply from the printer\n", stderr);
        return;
    }

    char set[128] = "", clear[128] = "";
    for (size_t i = 0; i < sizeof(status_reasons) / sizeof(status_reasons[0]); i++) {
        char *list = (flags & status_reasons[i].flag) ? set : clear;
        if (*list)
            strcat(list, ",");
        strcat(list, status_reasons[i].reason);
        if (flags & status_reasons[i].flag)
            fprintf(stderr, "WARNING: Printer reports: %s\n", status_reasons[i].message);
    }
    if (*set)
        fprintf(stderr, "STATE: +%s\n", set);
    if (*clear)
        fprintf(stderr, "STATE: -%s\n", clear);
}

int main(int argc, char *argv[])
{
    if (argc < 6) {
        fputs("Usage: rastertowhtspl job-id user title copies options [file]\n", stderr);
        return 1;
    }

    int fd = 0;
    if (argc > 6 && (fd = open(argv[6], O_RDONLY)) < 0) {
        perror("ERROR: Unable to open raster file - ");
        return 1;
    }

    ppd_file_t *ppd = ppdOpenFile(getenv("PPD"));
    if (ppd) {
        cups_option_t *options = NULL;
        int num_options = cupsParseOptions(argv[5], 0, &options);
        ppdMarkDefaults(ppd);
        cupsMarkOptions(ppd, num_options, options);
        cupsFreeOptions(num_options, options);
    }

    job_options_t opt;
    resolve_options(ppd, &opt);
    if ((strstr(opt.paper_type, "LabelGaps") || strstr(opt.paper_type, "LabelMark")) && opt.gaps_height <= 0)
        fprintf(stderr, "WARNING: PaperType %s with GapsHeight %d; keeping the printer's gap setting\n",
                opt.paper_type, opt.gaps_height);

    ppd_size_t *size = ppd ? ppdPageSize(ppd, opt.page_size) : NULL;
    double width_mm = size ? size->width * 0.3528 : 0.0;
    double height_mm = size ? size->length * 0.3528 : 0.0;
    if (width_mm <= 1e-6 || height_mm <= 1e-6) {
        fprintf(stderr, "ERROR: Paper size must not less than 1.0 : (%f, %f)\n", width_mm, height_mm);
        return 1;
    }

    static char outbuf[1 << 16];
    setvbuf(stdout, outbuf, _IOFBF, sizeof(outbuf));

    int status_reporting = status_supported();
    if (status_reporting)
        report_status();

    static const char preamble[64] = {
#define NL8 '\n', '\n', '\n', '\n', '\n', '\n', '\n', '\n'
        NL8, NL8, NL8, NL8, NL8, NL8, NL8, NL8
#undef NL8
    };
    fwrite(preamble, 1, sizeof(preamble), stdout);

    cups_raster_t *ras = cupsRasterOpen(fd, CUPS_RASTER_READ);
    cups_page_header2_t header;
    unsigned char *pix = NULL;
    unsigned char *work = NULL;
    unsigned char *bitmap = NULL;
    size_t pix_cap = 0, work_cap = 0, bitmap_cap = 0;
    int status = 0;

    while (cupsRasterReadHeader2(ras, &header)) {
        if (header.cupsBitsPerPixel != 8) {
            fprintf(stderr, "ERROR:Unsupported bits per pixel : %u ! Requires 8 bits per pixel!\n",
                    header.cupsBitsPerPixel);
            status = 1;
            break;
        }
        if (header.cupsHeight == 0 || header.cupsBytesPerLine == 0)
            break;

        unsigned W = header.cupsWidth, H = header.cupsHeight;
        unsigned stride = header.cupsBytesPerLine;
        if (W > stride)
            W = stride;
        unsigned wb = (W + 7) / 8;
        size_t pix_len = (size_t)stride * H;
        size_t work_len = (size_t)W * H;
        size_t bitmap_len = (size_t)wb * H;

        if (pix_len > pix_cap || work_len > work_cap || bitmap_len > bitmap_cap) {
            if (pix_len > pix_cap) {
                free(pix);
                pix = malloc(pix_cap = pix_len);
            }
            if (work_len > work_cap) {
                free(work);
                work = malloc(work_cap = work_len);
            }
            if (bitmap_len > bitmap_cap) {
                free(bitmap);
                bitmap = malloc(bitmap_cap = bitmap_len);
            }
            if (!pix || !work || !bitmap) {
                fputs("ERROR: Out of memory\n", stderr);
                status = 1;
                break;
            }
        }

        write_page_setup(stdout, &header, &opt);
        fputs("CLS\r\n", stdout);

        if (cupsRasterReadPixels(ras, pix, (unsigned)pix_len) != pix_len) {
            fputs("DEBUG: Short pixel read, skipping page\n", stderr);
            continue;
        }

        render(work, pix, W, H, stride, &opt);
        pack(bitmap, work, W, H, opt.negative);

        fprintf(stdout, "BITMAP 0,0,%u,%u,0,", wb, H);
        fwrite(bitmap, 1, bitmap_len, stdout);
        fprintf(stdout, "\r\nPRINT 1,%u\r\n", header.NumCopies);
    }

    if (status_reporting)
        report_status();

    free(pix);
    free(work);
    free(bitmap);
    cupsRasterClose(ras);
    if (ppd)
        ppdClose(ppd);
    if (fd)
        close(fd);
    if (fflush(stdout) != 0)
        status = 1;
    return status;
}
