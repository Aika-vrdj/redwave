/* decks4all -- Copyright (C) 2026 Kim Schultz (@kimschultz.jpg, kimschultz.com.br)
 * SPDX-License-Identifier: GPL-3.0-or-later -- see LICENSE */
/* Modified for Redwave by Aika, 2026 (see CHANGES-REDWAVE.md) */
/* Drawing: the 720x720 two-deck screen and the browser.
 *
 *   0  .. 74   deck A header      title, artist, pills, time, BPM, tempo
 *   76 .. 108  deck A overview    whole track
 *   112.. 285  deck A waveform    scrolling, beat grid, cue, loop
 *   287.. 313  phase meter        beat-in-bar for both, phase offset
 *   315.. 488  deck B waveform
 *   492.. 524  deck B overview
 *   526.. 600  deck B header
 *   604.. 720  mixer              volumes, VU, filters, crossfader
 * Redwave: no hint bar under the decks (it was 676 .. 720 in decks4all);
 * the waveforms got its height. BROWSE, Settings and the editor keep theirs.
 */
#include "od2.h"
#include "plat.h"
#include "../third_party/stb_truetype.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

UiState g_ui;

extern const unsigned char font_semibold[], font_bold[];
extern const size_t font_semibold_len, font_bold_len;

/* ---- palette ----------------------------------------------------------- */
typedef UiCol Col;
typedef struct {
    Col bg, panel, line, text, dim, faint, deck[2], wlow, wmid, whigh, cue, loop, bar, good, mt, sel, hpf;
} Skin;
#define C(r, g, b) { r, g, b, 255 }
static const Skin SKINS[NSKINS] = {
    /* CLASSIC: the XDJ night look */
    { C(5,6,9), C(14,17,23), C(34,40,51), C(242,244,246), C(139,149,163), C(74,82,96),
      { C(47,143,255), C(255,138,31) }, C(31,99,255), C(255,161,26), C(245,245,245),
      C(255,140,0), C(255,210,63), C(255,59,59), C(60,200,80), C(224,48,48), C(27,42,68), C(0,200,170) },
    /* NEON: club blacklight, magenta / cyan RGB waveform */
    { C(0,0,4), C(10,8,22), C(38,30,70), C(240,244,255), C(150,140,200), C(80,70,120),
      { C(0,225,255), C(255,40,170) }, C(255,0,120), C(0,200,255), C(255,255,255),
      C(255,120,0), C(255,235,0), C(255,30,90), C(0,255,150), C(255,40,90), C(40,20,80), C(120,255,60) },
    /* DAYLIGHT: high-contrast light theme for outdoor gigs */
    { C(232,234,238), C(250,251,252), C(196,202,212), C(16,20,28), C(84,92,108), C(150,158,172),
      { C(0,96,220), C(225,92,0) }, C(14,32,84), C(0,128,200), C(120,196,255),
      C(232,104,0), C(210,150,0), C(214,30,30), C(10,150,60), C(205,30,40), C(200,216,244), C(0,150,130) },
    /* CANDY: plum night, hot pink and lavender decks, pastel waveform */
    { C(24,8,24), C(44,14,42), C(92,40,84), C(255,236,248), C(232,168,214), C(146,86,132),
      { C(255,105,185), C(185,135,255) }, C(255,82,170), C(255,175,225), C(255,255,255),
      C(255,140,205), C(255,214,120), C(255,60,140), C(140,250,200), C(220,60,160), C(92,32,84), C(150,220,255) },
    /* RETRO: warm amber hi-fi, teal second deck, brown chrome */
    { C(20,14,8), C(38,28,16), C(82,62,32), C(255,222,152), C(204,164,96), C(122,92,52),
      { C(255,170,40), C(80,200,180) }, C(196,88,30), C(255,170,40), C(255,236,182),
      C(255,120,40), C(240,220,90), C(230,70,40), C(150,210,90), C(210,70,40), C(72,52,26), C(80,200,180) },
    /* BOOTH: club-player look -- black chrome, 3-band blue / amber / white waveform */
    { C(0,0,0), C(18,18,20), C(52,52,56), C(255,255,255), C(172,172,178), C(92,92,98),
      { C(40,130,255), C(255,150,0) }, C(0,96,255), C(255,166,0), C(255,255,255),
      C(255,140,0), C(255,205,0), C(255,0,0), C(0,220,90), C(255,60,60), C(44,44,50), C(0,200,255) },
    /* SAKURA: light blush theme, plum text, hot pink / violet decks, raspberry-pink-lilac waveform */
    { C(250,240,244), C(255,250,252), C(236,204,220), C(52,18,40), C(128,84,108), C(196,156,178),
      { C(226,46,134), C(132,84,214) }, C(150,18,88), C(236,82,152), C(176,126,232),
      C(236,96,40), C(204,136,0), C(214,28,92), C(18,150,92), C(206,36,112), C(250,212,230), C(0,140,150) },
    /* REDWAVE (Redwave): black and red like the logo -- crimson deck A, foam-white deck B,
     * deep red / red / foam waveform */
    { C(4,3,4), C(16,10,12), C(58,24,30), C(246,239,230), C(176,138,140), C(98,62,68),
      { C(232,44,68), C(244,232,220) }, C(142,16,32), C(232,44,68), C(255,226,214),
      C(255,107,107), C(255,196,90), C(255,40,64), C(90,210,130), C(232,44,68), C(64,16,26), C(255,150,120) },
    /* MIDNIGHT (Redwave): deep ink blue, ice-blue and violet decks, navy / sky / white waveform */
    { C(4,6,14), C(12,16,30), C(34,44,72), C(232,238,250), C(140,152,186), C(74,84,118),
      { C(80,170,255), C(176,120,255) }, C(36,72,200), C(90,180,255), C(236,244,255),
      C(255,150,60), C(255,214,90), C(255,70,90), C(70,220,160), C(240,70,100), C(28,40,80), C(90,230,220) },
    /* GRAPHITE (Redwave): neutral soft charcoal for long sets, muted gold and steel decks */
    { C(18,18,20), C(28,28,31), C(56,56,62), C(228,228,232), C(150,150,158), C(92,92,100),
      { C(236,190,90), C(130,180,220) }, C(110,110,122), C(200,170,110), C(236,236,240),
      C(236,150,70), C(230,210,120), C(220,80,70), C(110,200,120), C(220,80,80), C(54,54,64), C(120,200,200) },
};
#undef C
const char *SKIN_NAMES[NSKINS] = { "CLASSIC", "NEON", "DAYLIGHT", "CANDY", "RETRO", "BOOTH", "SAKURA", "REDWAVE", "MIDNIGHT", "GRAPHITE" };
static Col BG, PANEL, LINE, TEXT, DIM, FAINT, DECKC[2], W_LOW, W_MID, W_HIGH, CUEC, LOOPC, BARC, GOOD, MTC, SELC, HPFC;
static int g_skin = -1, g_skin_gen;

void ui_apply_skin(int k) {
    if (k < 0 || k >= NSKINS) k = 0;
    if (k == g_skin) return;
    const Skin *s = &SKINS[k];
    BG = s->bg; PANEL = s->panel; LINE = s->line; TEXT = s->text; DIM = s->dim; FAINT = s->faint;
    DECKC[0] = s->deck[0]; DECKC[1] = s->deck[1]; W_LOW = s->wlow; W_MID = s->wmid; W_HIGH = s->whigh;
    CUEC = s->cue; LOOPC = s->loop; BARC = s->bar; GOOD = s->good; MTC = s->mt; SELC = s->sel; HPFC = s->hpf;
    g_skin = k; g_skin_gen++;
}
static double g_disp[2];               /* smoothed display position, seconds */
static inline Uint32 argb(Col c) { return 0xFF000000u | (Uint32)c.r << 16 | (Uint32)c.g << 8 | c.b; }

static SDL_Renderer *R;
static void col(Col c) { SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a); }
static void cola(Col c, Uint8 a) { SDL_SetRenderDrawColor(R, c.r, c.g, c.b, a); }
static void fill(int x, int y, int w, int h) { SDL_Rect r = { x, y, w, h }; SDL_RenderFillRect(R, &r); }
static void frame(int x, int y, int w, int h) { SDL_Rect r = { x, y, w, h }; SDL_RenderDrawRect(R, &r); }
static void vline(int x, int y0, int y1) { SDL_RenderDrawLine(R, x, y0, x, y1); }

static void tri(float x0, float y0, float x1, float y1, float x2, float y2, Col c) {
    SDL_Vertex v[3] = {
        { { x0, y0 }, { c.r, c.g, c.b, c.a }, { 0, 0 } },
        { { x1, y1 }, { c.r, c.g, c.b, c.a }, { 0, 0 } },
        { { x2, y2 }, { c.r, c.g, c.b, c.a }, { 0, 0 } },
    };
    SDL_RenderGeometry(R, NULL, v, 3, NULL, 0);
}

/* ---- the mouse's targets ---------------------------------------------------
 * Drawing records each clickable area of this frame; main.c looks them up, so
 * a click always lands on what is on screen. Desktop only: the handheld has no
 * pointer, and its screens stay exactly as they were. */
#define HIT_MAX 192
static UiHit g_hit[HIT_MAX];
static int   g_nhit;
int ui_mouse_ui(void) { return plat_desktop(); }
int ui_deck_mouse(void) { return ui_mouse_ui() && g_set.mouse_decks; }
static void hit(int kind, int a, int x, int y, int w, int h) {
    if (!ui_mouse_ui() || g_nhit >= HIT_MAX || w <= 0 || h <= 0) return;
    g_hit[g_nhit++] = (UiHit){ kind, a, x, y, w, h };
}
int ui_hit_at(int x, int y, UiHit *out) {
    for (int i = g_nhit - 1; i >= 0; i--) {
        const UiHit *h = &g_hit[i];
        if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h) { if (out) *out = *h; return 1; }
    }
    return 0;
}
/* a filled disc, and a ring (outline of width th) */
static void disc(float cx, float cy, float r, Col c) {
    SDL_Vertex v[72]; int n = 0; SDL_Color sc = { c.r, c.g, c.b, c.a };
    for (int k = 0; k < 24; k++) {
        double a0 = k * 2 * M_PI / 24, a1 = (k + 1) * 2 * M_PI / 24;
        v[n++] = (SDL_Vertex){ { cx, cy }, sc, { 0, 0 } };
        v[n++] = (SDL_Vertex){ { cx + (float)cos(a0) * r, cy + (float)sin(a0) * r }, sc, { 0, 0 } };
        v[n++] = (SDL_Vertex){ { cx + (float)cos(a1) * r, cy + (float)sin(a1) * r }, sc, { 0, 0 } };
    }
    SDL_RenderGeometry(R, NULL, v, n, NULL, 0);
}
static void ring(float cx, float cy, float r, float th, Col c) {
    SDL_Vertex v[144]; int n = 0; SDL_Color sc = { c.r, c.g, c.b, c.a };
    for (int k = 0; k < 24; k++) {
        double a0 = k * 2 * M_PI / 24, a1 = (k + 1) * 2 * M_PI / 24;
        float c0 = (float)cos(a0), s0 = (float)sin(a0), c1 = (float)cos(a1), s1 = (float)sin(a1), ri = r - th;
        SDL_Vertex o0 = { { cx + c0 * r, cy + s0 * r }, sc, { 0, 0 } }, o1 = { { cx + c1 * r, cy + s1 * r }, sc, { 0, 0 } };
        SDL_Vertex i0 = { { cx + c0 * ri, cy + s0 * ri }, sc, { 0, 0 } }, i1 = { { cx + c1 * ri, cy + s1 * ri }, sc, { 0, 0 } };
        v[n++] = o0; v[n++] = o1; v[n++] = i0; v[n++] = i0; v[n++] = o1; v[n++] = i1;
    }
    SDL_RenderGeometry(R, NULL, v, n, NULL, 0);
}
/* icons, about 18 px, centred on cx, cy */
static void icon_library(float cx, float cy, Col c) {     /* three lines and a note */
    col(c);
    for (int k = 0; k < 3; k++) fill((int)cx - 9, (int)cy - 6 + k * 5, k < 2 ? 11 : 7, 2);
    fill((int)cx + 5, (int)cy - 8, 2, 12);
    fill((int)cx + 5, (int)cy - 8, 5, 2);
    disc(cx + 3.5f, cy + 4.5f, 3.2f, c);
}
static void icon_gear(float cx, float cy, Col c, Col hole) {
    SDL_Color sc = { c.r, c.g, c.b, c.a };
    for (int k = 0; k < 8; k++) {                         /* eight teeth: small rotated squares */
        double a = k * M_PI / 4; float ux = (float)cos(a), uy = (float)sin(a), px = -uy, py = ux;
        float r0 = 5.5f, r1 = 9.0f, w = 1.8f;
        SDL_Vertex q[6] = {
            { { cx + ux * r0 + px * w, cy + uy * r0 + py * w }, sc, { 0, 0 } }, { { cx + ux * r1 + px * w, cy + uy * r1 + py * w }, sc, { 0, 0 } },
            { { cx + ux * r0 - px * w, cy + uy * r0 - py * w }, sc, { 0, 0 } }, { { cx + ux * r0 - px * w, cy + uy * r0 - py * w }, sc, { 0, 0 } },
            { { cx + ux * r1 + px * w, cy + uy * r1 + py * w }, sc, { 0, 0 } }, { { cx + ux * r1 - px * w, cy + uy * r1 - py * w }, sc, { 0, 0 } },
        };
        SDL_RenderGeometry(R, NULL, q, 6, NULL, 0);
    }
    disc(cx, cy, 6.8f, c);
    disc(cx, cy, 2.8f, hole);
}
static void icon_play(float cx, float cy, Col c) { tri(cx - 6, cy - 8, cx - 6, cy + 8, cx + 8, cy, c); }
static void icon_pause(float cx, float cy, Col c) { col(c); fill((int)cx - 6, (int)cy - 8, 4, 16); fill((int)cx + 2, (int)cy - 8, 4, 16); }
static void icon_phones(float cx, float cy, Col c, Col bg) {   /* a headband and two cups */
    ring(cx, cy + 1, 8.5f, 2.2f, c);
    col(bg); fill((int)cx - 10, (int)cy + 1, 20, 9);
    col(c); fill((int)cx - 9, (int)cy, 4, 8); fill((int)cx + 5, (int)cy, 4, 8);
}
static void icon_loop(float cx, float cy, Col c) {            /* an infinity sign: two small rings */
    ring(cx - 4.2f, cy, 4.6f, 1.8f, c); ring(cx + 4.2f, cy, 4.6f, 1.8f, c);
}
/* a framed button: lit = filled with c (label in BG), else the panel with c's frame */
static void btn_box(int x, int y, int w, int h, Col c, int lit) {
    if (lit) { col(c); fill(x, y, w, h); }
    else { col(BG); fill(x, y, w, h); col(LINE); frame(x, y, w, h); }
}
/* ---- rating stars (drawn: the bundled fonts have no star) ---------------- */
/* one five-point star around cx, cy (outer radius r), as a fan of ten triangles;
 * part 0 the whole star, 1 only its left half (the triangles left of the axis) */
static void star_poly(float cx, float cy, float r, Col c, int part) {
    static float ux[10], uy[10]; static int init;
    if (!init) {
        for (int k = 0; k < 10; k++) {
            double a = -M_PI / 2 + k * M_PI / 5, rr = k & 1 ? 0.45 : 1.0;
            ux[k] = (float)(rr * cos(a)); uy[k] = (float)(rr * sin(a));
        }
        init = 1;
    }
    SDL_Vertex v[30]; int n = 0;
    SDL_Color sc = { c.r, c.g, c.b, c.a };
    for (int k = part ? 5 : 0; k < 10; k++) {
        int k2 = (k + 1) % 10;
        v[n++] = (SDL_Vertex){ { cx, cy }, sc, { 0, 0 } };
        v[n++] = (SDL_Vertex){ { cx + ux[k] * r, cy + uy[k] * r }, sc, { 0, 0 } };
        v[n++] = (SDL_Vertex){ { cx + ux[k2] * r, cy + uy[k2] * r }, sc, { 0, 0 } };
    }
    SDL_RenderGeometry(R, NULL, v, n, NULL, 0);
}
static const Col STAR_ON = { 245, 184, 46, 255 };   /* gold on every skin */
/* five stars from x (left edge), each h px across, halves of ten filled; a soft edge
 * (a slightly larger, faint star first) keeps them round at small sizes. Returns the width. */
static float stars(float x, float y, float h, int halves, Col on, Col off) {
    float step = h + 2, r = h / 2;
    for (int s = 0; s < 5; s++) {
        float cx = x + s * step + r, cy = y + r + 0.5f;
        int fill = halves - 2 * s;                     /* 2 full, 1 half, <= 0 empty */
        Col o = off; o.a = 70; star_poly(cx, cy, r + 0.8f, fill > 0 ? (Col){ on.r, on.g, on.b, 70 } : o, 0);
        star_poly(cx, cy, r, fill >= 2 ? on : off, 0);
        if (fill == 1) star_poly(cx, cy, r, on, 1);
    }
    return 5 * step - 2;
}

/* ---- fonts ------------------------------------------------------------- */
enum { F_SEMI, F_BOLD, NFONTS };
#define NSIZES 6
static const int SIZES[NSIZES] = { 13, 15, 17, 20, 24, 30 };
#define ATLAS 1024

typedef struct {
    stbtt_packedchar latin[224];    /* 32..255 */
    stbtt_packedchar ell[1];        /* U+2026 */
    stbtt_packedchar arrows[6];     /* U+2190..2195 */
    stbtt_packedchar shapes[15];    /* U+25B2..25C0 */
    float ascent;
    int   has_arrows, has_shapes;
} FontSize;

static FontSize    g_fs[NFONTS][NSIZES];
static SDL_Texture *g_atlas;

/* layout sizes that follow the screen (set in ui_init) */
#define RING_MAX 4096           /* wide layouts: 2 x width + 3 columns at +100 % */
static int g_ring = 2048, g_wave_h = 150, g_edwave_h = 270, g_dw = 228;
#define RING      g_ring
#define WAVE_H    g_wave_h       /* deck waveforms: (height - 374) / 2, 173 at 720 (no hint bar) */
#define ED_WAVE_H g_edwave_h     /* grid editor: 270 + (height - 720) */
#define OVMAX 1904               /* overview strips are width - 16 (704 at 720) */
#define OVW   (SCREEN_W - 16)

static int size_idx(int px) {
    for (int i = 0; i < NSIZES; i++) if (SIZES[i] >= px) return i;
    return NSIZES - 1;
}

static void textures_reset(void);

/* The glyph atlas: packed once (the metrics in g_fs are the same for every
 * renderer), then turned into a texture for each renderer that draws text --
 * the deck window, the screenshot renderer and the helper window. */
static unsigned char *g_font_bmp;            /* ATLAS x ATLAS coverage, kept after the first pack */
static unsigned char *font_bitmap(void) {
    if (g_font_bmp) return g_font_bmp;
    unsigned char *bmp = calloc(ATLAS * ATLAS, 1);
    stbtt_pack_context pc;
    if (!bmp || !stbtt_PackBegin(&pc, bmp, ATLAS, ATLAS, 0, 1, NULL)) { free(bmp); return NULL; }
    stbtt_PackSetOversampling(&pc, 2, 1);
    const unsigned char *data[NFONTS] = { font_semibold, font_bold };
    for (int f = 0; f < NFONTS; f++) {
        stbtt_fontinfo info;
        stbtt_InitFont(&info, data[f], stbtt_GetFontOffsetForIndex(data[f], 0));
        int asc, desc, gap; stbtt_GetFontVMetrics(&info, &asc, &desc, &gap);
        for (int s = 0; s < NSIZES; s++) {
            FontSize *fs = &g_fs[f][s];
            fs->ascent = asc * stbtt_ScaleForPixelHeight(&info, SIZES[s]);
            fs->has_arrows = stbtt_FindGlyphIndex(&info, 0x2190) != 0;
            fs->has_shapes = stbtt_FindGlyphIndex(&info, 0x25B2) != 0;
            stbtt_pack_range rg[4] = {
                { (float)SIZES[s], 32, NULL, 224, fs->latin, 0, 0 },
                { (float)SIZES[s], 0x2026, NULL, 1, fs->ell, 0, 0 },
                { (float)SIZES[s], 0x2190, NULL, 6, fs->arrows, 0, 0 },
                { (float)SIZES[s], 0x25B2, NULL, 15, fs->shapes, 0, 0 },
            };
            if (!stbtt_PackFontRanges(&pc, data[f], 0, rg, 4)) od2_log("ui: atlas full at font %d size %d", f, SIZES[s]);
        }
    }
    stbtt_PackEnd(&pc);
    return g_font_bmp = bmp;
}

SDL_Texture *ui_atlas_create(SDL_Renderer *r) {
    const unsigned char *bmp = font_bitmap();
    if (!bmp) return NULL;
    Uint32 *px = malloc(ATLAS * ATLAS * 4);
    if (!px) return NULL;
    for (int i = 0; i < ATLAS * ATLAS; i++) px[i] = ((Uint32)bmp[i] << 24) | 0xFFFFFF;
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, ATLAS, ATLAS);
    if (t) { SDL_UpdateTexture(t, NULL, px, ATLAS * 4); SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND); }
    free(px);
    return t;
}

int ui_init(SDL_Renderer *r) {
    R = r;
    g_ring = SCREEN_W * 2 + 3 <= 2048 ? 2048 : RING_MAX;
    g_wave_h = (SCREEN_H - 374) / 2;                 /* Redwave: the 46 px of the deck hint bar go to the waveforms */
    g_edwave_h = 270 + (SCREEN_H - 720);
    g_dw = (SCREEN_W - 36) / 3;
    if (g_ui.zoom <= 0) g_ui.zoom = 6.f;
    if (g_skin < 0) ui_apply_skin(0);
    textures_reset();
    g_atlas = ui_atlas_create(R);
    if (!g_atlas) return -1;
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    return 0;
}

static unsigned utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p++;
    if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = (c & 7) << 18 | (p[0] & 63) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3; }
    else if (c >= 0xE0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (c >= 0xC0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}

static stbtt_packedchar *glyph(FontSize *fs, unsigned cp) {
    if (cp >= 32 && cp < 256) return &fs->latin[cp - 32];
    if (cp == 0x2026) return &fs->ell[0];
    if (cp >= 0x2190 && cp <= 0x2195 && fs->has_arrows) return &fs->arrows[cp - 0x2190];
    if (cp >= 0x25B2 && cp <= 0x25C0 && fs->has_shapes) return &fs->shapes[cp - 0x25B2];
    return &fs->latin['?' - 32];
}

static float text_w(int font, int px, const char *s) {
    FontSize *fs = &g_fs[font][size_idx(px)];
    float w = 0;
    while (*s) w += glyph(fs, utf8_next(&s))->xadvance;
    return w;
}

/* ---- batched text ------------------------------------------------------
 * Every glyph of a frame goes into one vertex buffer (colour per vertex) and
 * is drawn with a single SDL_RenderGeometry call: ~400 glyphs become one GPU
 * draw instead of ~60 colour-state changes interleaved with fills. Text is
 * always the top layer, so drawing it last changes nothing on screen; the
 * one overlay drawn above text (the toast) flushes the batch first. */
#define TQ_MAX 2048
static SDL_Vertex g_tv[TQ_MAX * 4];
static int        g_ti[TQ_MAX * 6];
static int        g_tn;

static void text_flush(void) {
    if (!g_tn) return;
    if (!g_ti[5]) for (int i = 0; i < TQ_MAX; i++) {
        int v = i * 4, *ix = g_ti + i * 6;
        ix[0] = v; ix[1] = v + 1; ix[2] = v + 2; ix[3] = v + 2; ix[4] = v + 1; ix[5] = v + 3;
    }
    SDL_RenderGeometry(R, g_atlas, g_tv, g_tn * 4, g_ti, g_tn * 6);
    g_tn = 0;
}

/* draws s with its top-left at (x, y); returns the advance */
static float text(int font, int px, float x, float y, Col c, const char *s) {
    FontSize *fs = &g_fs[font][size_idx(px)];
    float x0 = x, base = y + fs->ascent;
    const float ia = 1.f / ATLAS;
    SDL_Color vc = { c.r, c.g, c.b, c.a };
    while (*s) {
        stbtt_packedchar *g = glyph(fs, utf8_next(&s));
        if (g->x1 > g->x0 && g->y1 > g->y0) {
            if (g_tn == TQ_MAX) text_flush();
            SDL_Vertex *v = g_tv + g_tn * 4;
            float l = x + g->xoff, t = base + g->yoff, r = x + g->xoff2, b = base + g->yoff2;
            float u0 = g->x0 * ia, v0 = g->y0 * ia, u1 = g->x1 * ia, v1 = g->y1 * ia;
            v[0] = (SDL_Vertex){ { l, t }, vc, { u0, v0 } };
            v[1] = (SDL_Vertex){ { r, t }, vc, { u1, v0 } };
            v[2] = (SDL_Vertex){ { l, b }, vc, { u0, v1 } };
            v[3] = (SDL_Vertex){ { r, b }, vc, { u1, v1 } };
            g_tn++;
        }
        x += g->xadvance;
    }
    return x - x0;
}

static void text_r(int font, int px, float xr, float y, Col c, const char *s) { text(font, px, xr - text_w(font, px, s), y, c, s); }
static void text_c(int font, int px, float xc, float y, Col c, const char *s) { text(font, px, xc - text_w(font, px, s) / 2, y, c, s); }
/* the header's BACK / CLOSE button, top right (desktop); returns how far right-aligned header text moves in */
static int back_button(const char *label, int hh) {
    if (!ui_mouse_ui()) return 0;
    const int w = 76, h = 30, x = SCREEN_W - 8 - w, y = (hh - h) / 2 > 6 ? (hh - h) / 2 : 6;
    btn_box(x, y, w, h, TEXT, 0);
    tri((float)x + 12, (float)y + h / 2.f, (float)x + 19, (float)y + h / 2.f - 6, (float)x + 19, (float)y + h / 2.f + 6, TEXT);
    text_c(F_BOLD, 15, x + w / 2.f + 6, y + 6, TEXT, label);
    hit(HIT_BACK, 0, x, y, w, h);
    return w + 8;
}


/* fit to max width with an ellipsis */
/* one pass: measure as we go and cut where the text plus an ellipsis fits */
static void text_fit(int font, int px, float x, float y, float maxw, Col c, const char *s) {
    FontSize *fs = &g_fs[font][size_idx(px)];
    float ell = glyph(fs, 0x2026)->xadvance, w = 0;
    const char *q = s, *cut = NULL;
    while (*q) {
        const char *at = q;
        float a = glyph(fs, utf8_next(&q))->xadvance;
        if (!cut && w + a + ell > maxw) cut = at;     /* last place an ellipsis still fits */
        w += a;
        if (w > maxw && cut) break;
    }
    if (w <= maxw || !cut) { text(font, px, x, y, c, s); return; }
    char buf[512]; size_t n = (size_t)(cut - s); if (n > 500) n = 500;
    memcpy(buf, s, n); memcpy(buf + n, "\xE2\x80\xA6", 4);
    text(font, px, x, y, c, buf);
}

static float pill(float x, float y, const char *s, Col bg, Col fg) {
    float w = text_w(F_SEMI, 13, s) + 12;
    col(bg); fill((int)x, (int)y, (int)w, 17);
    text(F_SEMI, 13, x + 6, y + 1, fg, s);
    return w + 5;
}

void ui_toast(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    vsnprintf(g_ui.toast, sizeof g_ui.toast, fmt, ap);
    va_end(ap);
    g_ui.toast_until = SDL_GetTicks() + 1600;
}

static void fmt_time(char *b, size_t n, double s, int sign) {
    if (s < 0) s = 0;
    long t = (long)floor(s * 10 + 0.5);                 /* round to tenths first: never "01:60.0" */
    snprintf(b, n, "%s%02ld:%02ld.%ld", sign ? "-" : "", t / 600, (t / 10) % 60, t % 10);
}

/* ---- waveform helpers --------------------------------------------------- */

typedef struct {
    Track *t; int cols; int len_key;
    uint8_t ov[OVMAX][NBANDS];
    int ov_w;
} Overview;
static Overview g_ov[3];

static void overview_update(int k, Track *t, double len) {
    Overview *o = &g_ov[k];
    int cols = t ? atomic_load_explicit(&t->wave_cols, memory_order_acquire) : 0;
    int key = (int)(len * 4);
    if (o->t == t && o->cols == cols && o->len_key == key) return;
    o->t = t; o->cols = cols; o->len_key = key; o->ov_w = OVW;
    memset(o->ov, 0, sizeof o->ov);
    if (!t || cols == 0 || len <= 0) return;
    double cps = WAVE_CPS, per = len * cps / o->ov_w;
    for (int x = 0; x < o->ov_w; x++) {
        int c0 = (int)(x * per), c1 = (int)((x + 1) * per);
        if (c1 <= c0) c1 = c0 + 1;
        for (int c = c0; c < c1 && c < cols; c++)
            for (int b = 0; b < NBANDS; b++)
                if (t->wave[c * NBANDS + b] > o->ov[x][b]) o->ov[x][b] = t->wave[c * NBANDS + b];
    }
}

static const float BANDG[NBANDS] = { 1.0f, 0.8f, 0.55f };
static int band_h(uint8_t v, float gain, int half) {
    float h = v / 255.f * gain;
    if (h > 1) h = 1;
    return (int)(h * half);
}

/* One waveform column into a pixel buffer: bands centred on cy, high on top.
 * Same picture the old per-frame rectangles drew, built once. */
static void wave_column(Uint32 *p, int pitch, int h, int cy, int half, const uint8_t m[NBANDS], float gain) {
    int hl = band_h(m[0], gain * BANDG[0], half), hm = band_h(m[1], gain * BANDG[1], half), hh = band_h(m[2], gain * BANDG[2], half);
    Uint32 cb = argb(BG), cl = argb(LINE), c0 = argb(W_LOW), c1 = argb(W_MID), c2 = argb(W_HIGH);
    for (int y = 0; y < h; y++) {
        int d = y > cy ? y - cy : cy - y;
        Uint32 c = d <= hh ? c2 : d <= hm ? c1 : d <= hl ? c0 : (d == 0 ? cl : cb);
        p[y * pitch] = c;
    }
}

/* ---- GPU caches ---------------------------------------------------------
 * The scrolling waveforms live in a ring texture per deck, indexed by
 * absolute pixel column at the current zoom. A frame only computes the few
 * columns that scrolled in and uploads them; drawing is two textured quads
 * at a sub-pixel offset, so the scroll is perfectly even. */
/* 2048 slots: enough for a full screen even at +100 % tempo, where the
 * waveform is drawn squeezed to half width (see ring_draw). */

typedef struct {
    SDL_Texture *tex;
    Uint32  *px;                 /* h rows x RING columns */
    int      h;
    int64_t tag[RING_MAX];
    int     comp[RING_MAX];      /* wave columns available when computed */
    uint8_t dirty[RING_MAX];
    const Track *t; float zoom; int gen;
} WaveRing;
static WaveRing g_wr[3];         /* deck A, deck B, grid editor */

typedef struct {
    SDL_Texture *tex;
    Uint32 px[32 * OVMAX];
    const Track *t; int cols, key, gen; Uint32 at;
} OvTex;
static OvTex g_ovt[3];

static void textures_reset(void) {
    for (int k = 0; k < 3; k++) {
        WaveRing *w = &g_wr[k];
        if (w->tex) SDL_DestroyTexture(w->tex);
        if (g_ovt[k].tex) SDL_DestroyTexture(g_ovt[k].tex);
        int nh = k == 2 ? ED_WAVE_H : WAVE_H;
        if (w->px && w->h != nh) { free(w->px); w->px = NULL; }   /* the deck buttons on / off: another height */
        w->h = nh;
        if (!w->px) w->px = calloc((size_t)w->h * RING, sizeof(Uint32));
        w->tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, RING, w->h);
        g_ovt[k].tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, OVW, 32);
        if (w->tex) { SDL_SetTextureBlendMode(w->tex, SDL_BLENDMODE_NONE); SDL_SetTextureScaleMode(w->tex, SDL_ScaleModeLinear); }
        if (g_ovt[k].tex) SDL_SetTextureBlendMode(g_ovt[k].tex, SDL_BLENDMODE_NONE);
        w->t = NULL; w->gen = -1;
        g_ovt[k].t = NULL; g_ovt[k].gen = -1;
    }
}

/* Upload the changed column spans. Each span is packed into a tight buffer
 * first: with a pitch that matches the rect, SDL's GLES2 backend hands it
 * straight to glTexSubImage2D instead of allocating and copying every call. */
static void ring_upload(WaveRing *w) {
    static Uint32 *stage; static size_t stage_n;
    for (int s = 0; s < RING; ) {
        if (!w->dirty[s]) { s++; continue; }
        int e = s; while (e < RING && w->dirty[e]) { w->dirty[e] = 0; e++; }
        int cw = e - s;
        size_t need = (size_t)cw * w->h;
        if (need > stage_n) { free(stage); stage = malloc(need * 4); stage_n = stage ? need : 0; }
        SDL_Rect rc = { s, 0, cw, w->h };
        if (stage) {
            for (int y = 0; y < w->h; y++) memcpy(stage + (size_t)y * cw, w->px + (size_t)y * RING + s, (size_t)cw * 4);
            SDL_UpdateTexture(w->tex, &rc, stage, cw * 4);
        } else SDL_UpdateTexture(w->tex, &rc, w->px + s, RING * 4);
        s = e;
    }
}

/* Draw a track's scrolling waveform centred on pos (seconds).
 * Columns are built once at the zoom's pixel rate and cached by absolute
 * column; tempo only changes how wide they are drawn. A deck playing at
 * speed s shows its source audio squeezed by 1/s, so two synced decks show
 * their beats at the same screen spacing across the whole width -- not just
 * at the playhead. Source time t lands at x = cx + (t - pos) * pps / speed. */
static void ring_draw(WaveRing *w, const Track *t, double pos, float zoom, double speed, int y0) {
    const int cx = SCREEN_W / 2, h = w->h, half = h / 2 - 2;
    double spp = zoom / SCREEN_W, pps = SCREEN_W / zoom;
    int cols = atomic_load_explicit(&((Track *)t)->wave_cols, memory_order_acquire);
    float gain = t->wave_gain;
    if (w->t != t || w->zoom != zoom || w->gen != g_skin_gen) {
        for (int s = 0; s < RING; s++) w->tag[s] = INT64_MIN;
        w->t = t; w->zoom = zoom; w->gen = g_skin_gen;
    }
    double P = pos * pps;                              /* playhead, absolute source pixels */
    int64_t X0 = (int64_t)floor(P - cx * speed);
    int N = (int)ceil(SCREEN_W * speed) + 3; if (N > RING) N = RING;
    for (int i = 0; i < N; i++) {
        int64_t X = X0 + i;
        int s = (int)(((X % RING) + RING) % RING);
        if (w->tag[s] == X && (w->comp[s] < 0 || w->comp[s] >= cols)) continue;
        int c0 = (int)floor(X * spp * WAVE_CPS), c1 = (int)floor((X + 1) * spp * WAVE_CPS);
        if (c1 <= c0) c1 = c0 + 1;
        uint8_t m[NBANDS] = { 0, 0, 0 };
        for (int c = c0 < 0 ? 0 : c0; c < c1 && c < cols; c++)
            for (int b = 0; b < NBANDS; b++) if (t->wave[c * NBANDS + b] > m[b]) m[b] = t->wave[c * NBANDS + b];
        wave_column(w->px + s, RING, h, h / 2, half, m, gain);
        w->tag[s] = X; w->comp[s] = c1 > cols && c0 >= 0 ? cols : -1;
        w->dirty[s] = 1;
    }
    ring_upload(w);
    if (!w->tex) return;
    int s0 = (int)(((X0 % RING) + RING) % RING);
    float k = (float)(1.0 / speed);
    float fx = (float)(cx + ((double)X0 - P) / speed);
    int first = RING - s0 < N ? RING - s0 : N;
    SDL_Rect sr = { s0, 0, first, h };
    SDL_FRect dr = { fx, (float)y0, first * k, (float)h };
    SDL_RenderCopyF(R, w->tex, &sr, &dr);
    if (first < N) {
        SDL_Rect sr2 = { 0, 0, N - first, h };
        SDL_FRect dr2 = { fx + first * k, (float)y0, (N - first) * k, (float)h };
        SDL_RenderCopyF(R, w->tex, &sr2, &dr2);
    }
}

/* display speed of a deck: its tempo, clamped so WIDE -100 % stays drawable */
static double deck_view_speed(const Deck *d) {
    double s = 1.0 + d->tempo;
    return s < 0.25 ? 0.25 : s;
}

/* ---- deck pieces --------------------------------------------------------- */

static void draw_header(const Deck *d, int y0) {
    const Track *t = d->track;
    Col dc = DECKC[d->id];
    col(PANEL); fill(0, y0, SCREEN_W, 74);
    /* badge */
    col(dc); fill(8, y0 + 12, 46, 46);
    char L[2] = { (char)('A' + d->id), 0 };
    text_c(F_BOLD, 30, 31, y0 + 17, BG, L);

    char b[64];
    if (!t) {
        text(F_SEMI, 24, 64, y0 + 8, FAINT, "No track");
        /* how to reach BROWSE from what the user last touched (BROWSER is START in the default pad map) */
        text_fit(F_SEMI, 17, 64, y0 + 38, SCREEN_W - 370, FAINT, !g_ui.kb_hints ? "START to browse"
             : g_set.kb_hotkeys ? "ENTER to browse  \xC2\xB7  F1 shows the keys"
             : "BROWSE from the controller  \xC2\xB7  F2 library  \xC2\xB7  F4 Settings  \xC2\xB7  F1 keys");
        return;
    }
    text_fit(F_SEMI, 24, 64, y0 + 4, SCREEN_W - 370, TEXT, t->title[0] ? t->title : "Untitled");
    text_fit(F_SEMI, 17, 64, y0 + 32, SCREEN_W - 370, DIM, t->artist[0] ? t->artist : "");

    /* pills */
    float px = 64; float py = y0 + 54;
    int an = atomic_load(&((Track *)t)->analysed);
    int st = atomic_load(&((Track *)t)->decode_state);
    const Deck *other = &g_eng.deck[!d->id];
    if (g_eng.pfl[d->id]) px += pill(px, py, "HP CUE", LOOPC, BG);
    if (d->sync) px += pill(px, py, "SYNC", dc, BG);
    else if (other->sync && deck_has_grid(d)) px += pill(px, py, "MASTER", LINE, TEXT);
    if (d->keylock) px += pill(px, py, "MT", MTC, TEXT);
    if (d->hpf_lock) { snprintf(b, sizeof b, "HPF %d", (int)g_eng.hpf_hz); px += pill(px, py, b, HPFC, BG); }
    if (g_ui.fx_lock[d->id][0]) px += pill(px, py, "UP LOCK", LOOPC, BG);
    if (g_ui.fx_lock[d->id][1]) px += pill(px, py, "DN LOCK", LOOPC, BG);
    if (d->loop_on) {
        if (d->loop_beats < 1) snprintf(b, sizeof b, "LOOP 1/%g", 1 / d->loop_beats);
        else snprintf(b, sizeof b, "LOOP %g", d->loop_beats);
        px += pill(px, py, b, LOOPC, BG);
    }
    {                                                   /* key: as it sounds now (shift, and the tempo without key lock) */
        int ek = deck_key_effective(d);
        if (ek) {
            px += pill(px, py, key_text(ek), LINE, TEXT);
            if (d->key_shift) {
                snprintf(b, sizeof b, "%+d", d->key_shift);
                text(F_BOLD, 13, px - 3, py + 1, dc, b);
                px += text_w(F_BOLD, 13, b) + 4;
            }
        } else if (t->key[0]) px += pill(px, py, t->key, LINE, TEXT);   /* a tag that is no key */
    }
    if (st == 0) px += pill(px, py, "LOADING", LINE, DIM);
    else if (an == 0) px += pill(px, py, "ANALYSING", LINE, DIM);
    else if (an < 0) px += pill(px, py, "NO GRID", LINE, DIM);
    if (st < 0) px += pill(px, py, "LOAD FAILED", MTC, TEXT);

    /* time */
    double len = deck_length(d), pos = g_disp[d->id];
    if (st == 0) {
        snprintf(b, sizeof b, "%02d:%02d", (int)(len / 60), (int)len % 60);
        text_r(F_SEMI, 15, SCREEN_W - 164, y0 + 10, DIM, "DECODED");
        text_r(F_BOLD, 24, SCREEN_W - 164, y0 + 28, DIM, b);
    } else {
        fmt_time(b, sizeof b, len - pos, 1);
        int warn = len - pos < 30 && d->playing && ((SDL_GetTicks() / 400) & 1);
        text_r(F_BOLD, 24, SCREEN_W - 164, y0 + 6, warn ? BARC : TEXT, b);
        fmt_time(b, sizeof b, pos, 0);
        text_r(F_SEMI, 15, SCREEN_W - 164, y0 + 36, DIM, b);
    }

    /* tempo block */
    double bpm = deck_bpm(d);
    if (bpm > 0) snprintf(b, sizeof b, "%.2f", bpm); else snprintf(b, sizeof b, "--.--");
    text_r(F_BOLD, 30, SCREEN_W - 8, y0 + 2, bpm > 0 ? TEXT : FAINT, b);
    snprintf(b, sizeof b, "%+.2f%%", d->tempo * 100);
    text_r(F_SEMI, 17, SCREEN_W - 8, y0 + 38, fabs(d->tempo) < 0.00005 ? DIM : TEXT, b);
    snprintf(b, sizeof b, "\xC2\xB1%.0f", d->range * 100);
    text_r(F_SEMI, 13, SCREEN_W - 8 - text_w(F_SEMI, 17, "+0.00%") - 8, y0 + 41, FAINT, b);
    {                                                   /* TAP BPM: the taps so far and their BPM, else "BPM" */
        double tb = 0; int tn = deck_tap_status(d->id, g_tap_clock(), &tb);
        if (tn < 0) text_r(F_SEMI, 13, SCREEN_W - 8, y0 + 56, LOOPC, "TAP: FINDING THE BEAT");
        else if (tn == 1) text_r(F_SEMI, 13, SCREEN_W - 8, y0 + 56, LOOPC, "TAP 1");
        else if (tn > 1) { snprintf(b, sizeof b, "TAP %d  %.1f", tn, tb); text_r(F_SEMI, 13, SCREEN_W - 8, y0 + 56, LOOPC, b); }
        else text_r(F_SEMI, 13, SCREEN_W - 8, y0 + 56, FAINT, "BPM");
    }
    if (ui_deck_mouse()) hit(HIT_TAP, d->id, SCREEN_W - 112, y0 + 2, 108, 36);   /* the BPM number: a click taps */
}

/* Whole-track overview strip (704 x 32 at x 8), cached in a texture.
 * Returns the track length it is scaled to, 0 if nothing to show. */
static double overview_strip(int slot, const Track *t, double len, int y0) {
    const int x0 = 8, h = 32, half = h / 2, cy = y0 + half;
    col(BG); fill(0, y0, SCREEN_W, h);
    /* Scale to the whole track as soon as it is known: a cached waveform is
     * complete before decoding is, so use whichever is longer. */
    if (t) {
        double wl = atomic_load(&((Track *)t)->wave_cols) / WAVE_CPS;
        if (atomic_load(&((Track *)t)->analysed) != 0 && wl > len) len = wl;
    }
    col(LINE); SDL_RenderDrawLine(R, x0, cy, x0 + OVW - 1, cy);
    if (!t || len <= 0) return 0;
    /* rebuild the cached picture when the data, length or skin changed;
     * while a track is still streaming in, at most 5 times a second */
    OvTex *ot = &g_ovt[slot];
    int cols = atomic_load_explicit(&((Track *)t)->wave_cols, memory_order_acquire), key = (int)(len * 4);
    Uint32 now = SDL_GetTicks();
    int changed = ot->t != t || ot->gen != g_skin_gen || ot->cols != cols || ot->key != key;
    if (changed && (ot->t != t || ot->gen != g_skin_gen || now - ot->at > 200)) {
        overview_update(slot, (Track *)t, len);
        Overview *o = &g_ov[slot];
        for (int x = 0; x < OVW; x++) wave_column(ot->px + x, OVW, h, half, half - 1, o->ov[x], t->wave_gain);
        if (ot->tex) SDL_UpdateTexture(ot->tex, NULL, ot->px, OVW * 4);
        ot->t = t; ot->gen = g_skin_gen; ot->cols = cols; ot->key = key; ot->at = now;
    }
    SDL_Rect dst = { x0, y0, OVW, h };
    if (ot->tex) SDL_RenderCopy(R, ot->tex, NULL, &dst);
    return len;
}

/* hot cue colours (fixed, like the pads of most controllers) */
static const Col HOTC[8] = {
    { 230, 60, 60, 255 }, { 245, 150, 40, 255 }, { 240, 215, 50, 255 }, { 90, 210, 90, 255 },
    { 60, 200, 210, 255 }, { 70, 120, 240, 255 }, { 160, 90, 230, 255 }, { 235, 90, 180, 255 },
};

static double g_ovlen[2], g_spp[2];                /* for the mouse: what the last frame showed */
double ui_overview_seconds(int k, int x) {
    if (k < 0 || k > 1 || g_ovlen[k] <= 0) return -1;
    double s = (x - 8) / (double)OVW * g_ovlen[k];
    return s < 0 ? 0 : s > g_ovlen[k] ? g_ovlen[k] : s;
}
double ui_wave_spp(int k) { return k >= 0 && k < 2 ? g_spp[k] : 0; }
static int g_split_y = 301, g_mixer_y = 604;        /* the phase row's middle, the mixer's top (last frame) */
int ui_deck_at(int y) { return y < 0 ? -1 : y < g_split_y ? 0 : y < g_mixer_y ? 1 : -1; }

static void draw_overview(const Deck *d, int y0) {
    const int x0 = 8, h = 32;
    const Track *t = d->track;
    double len = overview_strip(d->id, t, deck_length(d), y0);
    g_ovlen[d->id] = len;
    if (len <= 0) return;
    if (ui_deck_mouse()) hit(HIT_OVERVIEW, d->id, x0, y0, OVW, h);
    Overview *o = &g_ov[d->id]; o->ov_w = OVW;
    double pos = g_disp[d->id];
    int play_x = (int)(pos / len * o->ov_w);
    /* played part dimmed */
    cola(BG, 150); fill(x0, y0, play_x, h);
    /* minute ticks */
    cola(FAINT, 200);
    for (int m = 1; m * 60 < len; m++) { int x = x0 + (int)(m * 60 / len * o->ov_w); vline(x, y0 + h - 4, y0 + h - 1); }
    /* loop, cue, playhead */
    if (d->loop_on) {
        int a = x0 + (int)(d->loop_start / t->rate / len * o->ov_w), b = x0 + (int)(d->loop_end / t->rate / len * o->ov_w);
        cola(LOOPC, 90); fill(a, y0, b - a + 1, h);
    }
    int cx = x0 + (int)(d->cue / t->rate / len * o->ov_w);
    tri(cx - 4, y0, cx + 4, y0, cx, y0 + 6, CUEC);
    for (int i = 0; i < 8; i++) if (t->hotcue[i] >= 0) {          /* hot cues: small ticks at the bottom */
        int hx = x0 + (int)(t->hotcue[i] / len * o->ov_w);
        col(HOTC[i]); fill(hx - 1, y0 + h - 7, 3, 7);
    }
    col(TEXT); fill(x0 + play_x - 1, y0, 2, h);
}

static void draw_wave(const Deck *d, int y0, int h) {
    const int cx = SCREEN_W / 2, cy = y0 + h / 2;
    const Track *t = d->track;
    if (!t) { col(BG); fill(0, y0, SCREEN_W, h); col(LINE); SDL_RenderDrawLine(R, 0, cy, SCREEN_W, cy); }
    Col dc = DECKC[d->id];
    char L[2] = { (char)('A' + d->id), 0 };
    if (!t) { text(F_BOLD, 20, 8, y0 + 4, FAINT, L); return; }

    double pos = g_disp[d->id];
    double speed = deck_view_speed(d);
    double spp = g_ui.zoom / SCREEN_W * speed;         /* source seconds per screen pixel */
    double pps = SCREEN_W / g_ui.zoom / speed;         /* screen pixels per source second */
    ring_draw(&g_wr[d->id], t, pos, g_ui.zoom, speed, y0);
    g_spp[d->id] = spp;
    if (ui_deck_mouse()) hit(HIT_WAVE, d->id, 0, y0, SCREEN_W, h);

    /* beat grid */
    if (deck_has_grid(d)) {
        double per = 60.0 / t->bpm, fb = t->first_beat;
        double tl = pos - cx * spp, tr = pos + (SCREEN_W - cx) * spp;
        long k0 = (long)ceil((tl - fb) / per), k1 = (long)floor((tr - fb) / per);
        for (long k = k0; k <= k1; k++) {
            double bt = fb + k * per;
            if (bt < 0) continue;
            float x = (float)(cx + (bt - pos) * pps);
            int bar = (k % 4 + 4) % 4 == 0;
            if (bar) {
                col(BARC);
                SDL_FRect m1 = { x - 1, (float)y0, 2, 7 }, m2 = { x - 1, (float)(y0 + h - 7), 2, 7 };
                SDL_RenderFillRectF(R, &m1); SDL_RenderFillRectF(R, &m2);
                cola(BARC, 110); SDL_FRect l = { x - 0.5f, (float)(y0 + 7), 1, (float)(h - 14) }; SDL_RenderFillRectF(R, &l);
            } else { cola(TEXT, 70); SDL_FRect l = { x - 0.5f, (float)y0, 1, (float)h }; SDL_RenderFillRectF(R, &l); }
        }
    }
    /* loop region */
    if (d->loop_on) {
        int a = cx + (int)lround((d->loop_start / t->rate - pos) * pps);
        int b = cx + (int)lround((d->loop_end / t->rate - pos) * pps);
        cola(LOOPC, 55); fill(a, y0, b - a, h);
        col(LOOPC); fill(a - 1, y0, 2, h); fill(b - 1, y0, 2, h);
    }
    /* cue */
    int qx = cx + (int)lround((d->cue / t->rate - pos) * pps);
    if (qx > -8 && qx < SCREEN_W + 8) {
        col(CUEC); vline(qx, y0, y0 + h);
        tri(qx - 6, y0, qx + 6, y0, qx, y0 + 9, CUEC);
    }
    /* hot cues: a thin line and a numbered tab at the bottom */
    for (int i = 0; i < 8; i++) {
        if (t->hotcue[i] < 0) continue;
        int hx = cx + (int)lround((t->hotcue[i] - pos) * pps);
        if (hx < -16 || hx > SCREEN_W + 2) continue;
        char nb[2] = { (char)('1' + i), 0 };
        cola(HOTC[i], 150); vline(hx, y0, y0 + h);
        col(HOTC[i]); fill(hx, y0 + h - 15, 12, 15);
        text_c(F_BOLD, 13, hx + 6.f, y0 + h - 16, BG, nb);
    }
    /* playhead */
    col(TEXT); fill(cx - 1, y0, 2, h);
    tri(cx - 7, y0, cx + 7, y0, cx, y0 + 8, dc);
    tri(cx - 7, y0 + h, cx + 7, y0 + h, cx, y0 + h - 8, dc);
    /* deck letter */
    col(dc); fill(0, y0, 4, h);
    text(F_BOLD, 20, 10, y0 + 4, dc, L);
    if (!d->playing && d->cue_preview == 0 && d->track) {
        float a = fabsf(d->jog);
        if (a > 0.1f) text(F_SEMI, 13, 10, y0 + h - 20, DIM, a > 0.7f ? "SEARCH >>" : "SCRUB");
    }
}

/* a song dragged out of the library window over this deck: where it would go */
static void draw_drop(const Deck *d, int y0, int h) {
    if (g_ui.drop_deck != d->id + 1) return;
    Col dc = d->playing ? FAINT : DECKC[d->id];
    col(dc); for (int i = 0; i < 3; i++) frame(i, y0 + i, SCREEN_W - 2 * i, h - 2 * i);
    char b[64];
    snprintf(b, sizeof b, d->playing ? "Deck %c is playing -- pause it to load" : "Drop to load on deck %c", 'A' + d->id);
    float w = text_w(F_BOLD, 20, b) + 24;
    cola(BG, 220); fill((int)(SCREEN_W / 2.f - w / 2), y0 + h / 2 - 16, (int)w, 32);
    text_c(F_BOLD, 20, SCREEN_W / 2.f, y0 + h / 2 - 12, d->playing ? DIM : TEXT, b);
}

/* ---- the deck buttons (the decks by mouse) -----------------------------------
 * One row per deck, between its header and overview (deck B: below its overview):
 * CUE  play  SYNC  phones  |  -8 +8  |  /2  loop  x2  |  hot cues 1-4. A lit button
 * is filled with the deck colour; a set hot cue has the deck colour's frame and
 * number. Each button takes clicks over the row's whole height (34 px). */
#define DROW_H 34
static void draw_deck_row(const Deck *d, int y0) {
    const int k = d->id, g = 4, gg = 16, bh = 30, by = y0 + 2;
    const Track *t = d->track;
    Col dc = DECKC[k];
    col(BG); fill(0, y0, SCREEN_W, DROW_H);
    float bw = (SCREEN_W - 16 - 9 * g - 3 * gg) / 13.f, x = 8;
    int held = g_ui.mouse_held[k];
    char b[24];
    for (int id = 0; id < DB_N; id++) {
        int x0 = (int)lroundf(x), x1 = (int)lroundf(x + bw), w = x1 - x0;
        int hot = id >= DB_HOT1 ? id - DB_HOT1 : -1, set = hot >= 0 && t && t->hotcue[hot] >= 0;
        int on = (held >> id) & 1;
        if (id == DB_CUE) on |= d->cue_preview != 0;
        if (id == DB_PLAY) on |= d->playing;
        if (id == DB_SYNC) on |= d->sync;
        if (id == DB_PFL) on |= g_eng.pfl[k];
        if (id == DB_LOOP) on |= d->loop_on;
        Col fg = on ? BG : set ? dc : t || id == DB_PFL ? TEXT : FAINT;
        if (on) { col(dc); fill(x0, by, w, bh); }
        else { col(PANEL); fill(x0, by, w, bh); col(set ? dc : LINE); frame(x0, by, w, bh); }
        float cx = x0 + w / 2.f, cy = by + bh / 2.f;
        switch (id) {
        case DB_CUE: text_c(F_BOLD, 17, cx, by + 5, fg, "CUE"); break;
        case DB_PLAY: if (d->playing) icon_pause(cx, cy, fg); else icon_play(cx, cy, fg); break;
        case DB_SYNC: text_c(F_BOLD, 17, cx, by + 5, fg, "SYNC"); break;
        case DB_PFL: icon_phones(cx, cy, fg, on ? dc : PANEL); break;
        case DB_JB8: text_c(F_BOLD, 17, cx, by + 5, fg, "-8"); break;
        case DB_JF8: text_c(F_BOLD, 17, cx, by + 5, fg, "+8"); break;
        case DB_LHALF: text_c(F_BOLD, 17, cx, by + 5, fg, "\xC3\xB7" "2"); break;
        case DB_LX2: text_c(F_BOLD, 17, cx, by + 5, fg, "\xC3\x97" "2"); break;
        case DB_LOOP: {
            if (d->loop_beats < 1) snprintf(b, sizeof b, "1/%g", 1 / d->loop_beats); else snprintf(b, sizeof b, "%g", d->loop_beats);
            float tw = text_w(F_BOLD, 15, b), cw = 18 + 3 + tw, lx = cx - cw / 2;
            if (cw > w - 4) { lx = x0 + 2; }
            icon_loop(lx + 9, cy, fg);
            text_fit(F_BOLD, 15, lx + 21, by + 6, x1 - 2 - (lx + 21), fg, b);
            break;
        }
        default: snprintf(b, sizeof b, "%d", hot + 1); text_c(F_BOLD, 17, cx, by + 5, fg, b); break;
        }
        hit(HIT_DECK_BTN, k * DB_N + id, x0 - g / 2, y0, w + g, DROW_H);
        x += bw + (id == DB_PFL || id == DB_JF8 || id == DB_LX2 ? gg : g);
    }
}

/* deck waveforms: the spare height, less the two button rows when they show */
static void wave_layout(int dm) {
    int h = (SCREEN_H - 374 - (dm ? 2 * DROW_H : 0)) / 2;
    if (h != g_wave_h) { g_wave_h = h; textures_reset(); }
}

static void draw_phase(int y0) {
    const int h = 26;
    col(PANEL); fill(0, y0, SCREEN_W, h);
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        int x0 = k == 0 ? 10 : SCREEN_W - 10 - 4 * 40;
        int lit = -1;
        if (deck_has_grid(d)) {
            double ph = deck_beat_phase(d);
            lit = ((int)floor(ph) % 4 + 4) % 4;
        }
        for (int i = 0; i < 4; i++) {
            Col c = i == lit ? (i == 0 ? BARC : DECKC[k]) : LINE;
            if (i == lit && !d->playing) c.a = 140;
            col(c); fill(x0 + i * 40, y0 + 7, 36, 12);
        }
    }
    /* phase offset of B against A */
    const Deck *a = &g_eng.deck[0], *b = &g_eng.deck[1];
    int mx0 = 190, mw = SCREEN_W - 380, mcx = mx0 + mw / 2, my = y0 + 13;
    col(LINE); SDL_RenderDrawLine(R, mx0, my, mx0 + mw, my);
    col(FAINT); vline(mcx, y0 + 4, y0 + h - 4);
    if (deck_has_grid(a) && deck_has_grid(b) && a->playing && b->playing) {
        double e = deck_beat_phase(b) - deck_beat_phase(a);
        e -= floor(e + 0.5);
        int x = mcx + (int)(e * 2 * (mw / 2));
        Col c = fabs(e) < 0.02 ? GOOD : (fabs(e) < 0.08 ? LOOPC : BARC);
        col(c); fill(x - 4, y0 + 5, 8, h - 10);
        char t[32];
        double ms = e * 60000.0 / deck_bpm(a);
        if (fabs(e) < 0.02) snprintf(t, sizeof t, "IN PHASE");
        else snprintf(t, sizeof t, "B %+.0f ms", ms);
        text_c(F_SEMI, 13, mcx, y0 + 6, fabs(e) < 0.02 ? GOOD : DIM, t);
    } else {
        text_c(F_SEMI, 13, mcx, y0 + 6, FAINT, "PHASE");
    }
}

/* one effect at depth a, e.g. "HPF 1.2k", "ECHO 1/4"; 0 if it makes no sound */
static int fx_one(char *b, size_t n, int t, float a) {
    if (t == FX_OFF) { snprintf(b, n, "FX OFF"); return 0; }
    if (t == FX_LPF || t == FX_HPF) {
        if (a > 0.97f) { snprintf(b, n, "%s CUT", FX_SHORT[t]); return 1; }
        float cut = fx_filter_hz(t, a);
        if (cut >= 1000) snprintf(b, n, "%s %.1fk", FX_SHORT[t], cut / 1000); else snprintf(b, n, "%s %.0f", FX_SHORT[t], cut);
    } else if (t == FX_ROLL || t == FX_GATE || t == FX_ECHO) {
        float dv = fx_division(a);
        snprintf(b, n, "%s 1/%d", FX_SHORT[t], (int)lroundf(1.f / dv));
    } else snprintf(b, n, "%s %d%%", FX_SHORT[t], (int)lroundf(a * 100));
    return 1;
}

/* "UP HPF  DN LPF" at rest; the live effect(s) and depth while in use --
 * both when the up and down effects are on together (one of them locked) */
static int fx_label(char *b, size_t n, int k, const float *amt) {
    int up = g_eng.fx_type[k][0], dn = g_eng.fx_type[k][1];
    int on0 = amt[0] >= 0.05f, on1 = amt[1] >= 0.05f;
    if (!on0 && !on1) { snprintf(b, n, "UP %s  DN %s", FX_SHORT[up], FX_SHORT[dn]); return 0; }
    char b0[40] = "", b1[40] = "";
    int l0 = on0 ? fx_one(b0, sizeof b0, up, amt[0]) : 0, l1 = on1 ? fx_one(b1, sizeof b1, dn, amt[1]) : 0;
    if (on0 && on1) snprintf(b, n, "%s + %s", b0, b1); else snprintf(b, n, "%s", on0 ? b0 : b1);
    return l0 || l1;
}

/* EQ indicator, centre-zero like the knob it shows: the white tick is 0 dB,
 * up = boost (to +6 dB at the top), down = cut, red cap + label = killed */
static void eq_bar(int x, int y, int w, int h, float knob, int killed, Col c, const char *lab) {
    col(BG); fill(x, y, w, h); col(LINE); frame(x, y, w, h);
    int mid = y + h / 2;
    int kill = killed || knob <= 0.002f;
    if (!kill) {
        float t = (knob - 0.5f) / 0.5f;                     /* -1 .. 1 */
        int len = (int)(fabsf(t) * (h / 2 - 2) + 0.5f);
        if (len > 0) { col(c); if (t > 0) fill(x + 2, mid - len, w - 4, len + 1); else fill(x + 2, mid, w - 4, len + 1); }
    } else { col(BARC); fill(x + 2, y + h - 6, w - 4, 4); }
    col(TEXT); fill(x - 2, mid, w + 4, 1);                  /* 0 dB tick */
    text_c(F_BOLD, 13, x + w / 2.f, y + h + 1, kill ? BARC : DIM, lab);
}

/* right-aligned text cut to maxw */
static void text_rfit(int font, int px, float xr, float y, float maxw, Col c, const char *s) {
    if (text_w(font, px, s) <= maxw) text_r(font, px, xr, y, c, s); else text_fit(font, px, xr - maxw, y, maxw, c, s);
}

#define MIX_TH 82                                     /* fader / knob travel */
/* a control the mouse moved whose MIDI fader / knob has not picked it up yet: a small amber
 * mark above it, until the controller takes over (switch ON and OFF) */
static int mx_act(int k, int ctl) {
    if (ctl == MX_VOL) return k ? ACT_B_VOL : ACT_A_VOL;
    if (ctl == MX_TRIM) return k ? ACT_B_TRIM : ACT_A_TRIM;
    return (k ? ACT_B_EQ_HI : ACT_A_EQ_HI) + ctl - MX_HI;
}
static void pick_mark(int k, int ctl, int cx, int y) {
    if (mapping_pickup_waiting(mx_act(k, ctl))) { col(LOOPC); fill(cx - 3, y, 6, 4); }
}
void ui_mixer_geom(int *fader_h, int *xf_w) { if (fader_h) *fader_h = MIX_TH - 4; if (xf_w) *xf_w = SCREEN_W - 500; }

/* the decks by mouse: per side VOL, its meter, TRIM, HI, MID, LOW 32 px apart (each takes
 * clicks 30 px wide), then three status lines; the CH line's TRIM goes under the TRIM bar */
static void mixer_side_mouse(int k, int y0, int centre_l) {
    const Deck *d = &g_eng.deck[k];
    Col dc = DECKC[k];
    int left = k == 0, ty = y0 + 8, th = MIX_TH;
    char b[48];
    #define MX(o, w) (left ? (o) : SCREEN_W - (o) - (w))
    int fx = MX(12, 14), vx = MX(30, 6);
    col(BG); fill(fx, ty, 14, th); col(LINE); frame(fx, ty, 14, th);
    int fh = (int)(d->volume * (th - 4));
    col(dc); fill(fx + 2, ty + th - 2 - fh, 10, fh);
    text_c(F_BOLD, 13, fx + 7.f, ty + th + 1, DIM, "VOL");
    hit(HIT_FADER, k * MX_N + MX_VOL, fx - 8, ty - 6, 30, th + 24);
    pick_mark(k, MX_VOL, fx + 7, ty - 6);
    float v = g_ui.vu[k];
    float db = v > 1e-5f ? 20 * log10f(v) : -60;
    float lvl = (db + 48) / 48; if (lvl < 0) lvl = 0; if (lvl > 1) lvl = 1;
    col(BG); fill(vx, ty, 6, th);
    for (int s = 0; s < 16; s++) {
        float on = (float)(s + 1) / 16 <= lvl;
        Col c = s >= 14 ? BARC : s >= 11 ? LOOPC : GOOD;
        cola(c, on ? 255 : 40);
        fill(vx, ty + th - (s + 1) * (th / 16), 6, th / 16 - 1);
    }
    {                                                   /* TRIM: centre = 0 dB, the label shows the dB once moved */
        int tx = MX(44, 14);
        float tg = trim_gain(d->trim);
        int moved = fabsf(d->trim - 0.5f) > 0.004f;
        if (!moved) snprintf(b, sizeof b, "TRIM");
        else if (tg <= 0) snprintf(b, sizeof b, "MUTE");
        else snprintf(b, sizeof b, "%+.1f", 20 * log10f(tg));
        eq_bar(tx, ty, 14, th, d->trim, tg <= 0, dc, "");
        text_c(F_BOLD, 13, tx + 7.f, ty + th + 1, tg <= 0 ? BARC : moved ? TEXT : DIM, b);
        hit(HIT_FADER, k * MX_N + MX_TRIM, tx - 8, ty - 6, 30, th + 24);
        pick_mark(k, MX_TRIM, tx + 7, ty - 6);
    }
    static const char *BL[3] = { "HI", "MID", "LOW" };
    for (int bnd = 0; bnd < 3; bnd++) {
        int ex = MX(76 + bnd * 32, 14);
        eq_bar(ex, ty, 14, th, d->eq[bnd], d->eq_kill[bnd], dc, BL[bnd]);
        hit(HIT_FADER, k * MX_N + MX_HI + bnd, ex - 8, ty - 6, 30, th + 24);
        pick_mark(k, MX_HI + bnd, ex + 7, ty - 6);
    }
    #undef MX
    /* status: effects (HPF lock), LOOP, KEY LOCK, as small as before */
    int lx = left ? 164 : SCREEN_W - 164;
    float maxw = left ? centre_l - 8 - lx : lx - (SCREEN_W - centre_l) - 8;
    if (maxw < 30) maxw = 30;
    float maxw3 = 250 - 18 - 12 - 164;                /* the third line ends 12 px before the crossfader's A / B */
    if (maxw3 > maxw) maxw3 = maxw;
    int live = fx_label(b, sizeof b, k, d->fx_amt);
    int rest = d->fx_amt[0] < 0.05f && d->fx_amt[1] < 0.05f;
    if (rest) snprintf(b, sizeof b, "%s %s", FX_SHORT[g_eng.fx_type[k][0]], FX_SHORT[g_eng.fx_type[k][1]]);   /* "HPF LPF": up, down */
    Col fc = live ? TEXT : FAINT;
    if (d->hpf_lock) {
        char hb[24]; snprintf(hb, sizeof hb, " +HPF %d", (int)g_eng.hpf_hz);
        if (rest) snprintf(b, sizeof b, "HPF LOCK %d", (int)g_eng.hpf_hz);
        else strncat(b, hb, sizeof b - strlen(b) - 1);
        fc = HPFC;
    }
    if (left) text_fit(F_SEMI, 15, lx, ty, maxw, fc, b); else text_rfit(F_SEMI, 15, lx, ty, maxw, fc, b);
    snprintf(b, sizeof b, "LOOP %s%g", d->loop_beats < 1 ? "1/" : "", d->loop_beats < 1 ? 1 / d->loop_beats : d->loop_beats);
    if (left) text_fit(F_SEMI, 15, lx, ty + 22, maxw, d->loop_on ? LOOPC : FAINT, b); else text_rfit(F_SEMI, 15, lx, ty + 22, maxw, d->loop_on ? LOOPC : FAINT, b);
    snprintf(b, sizeof b, "KEY LOCK");                /* lit when on, as LOOP */
    if (left) text_fit(F_SEMI, 15, lx, ty + 44, maxw3, d->keylock ? MTC : FAINT, b); else text_rfit(F_SEMI, 15, lx, ty + 44, maxw3, d->keylock ? MTC : FAINT, b);
}

static void draw_mixer(int y0) {
    const int h = 116, dm = ui_deck_mouse();
    col(PANEL); fill(0, y0, SCREEN_W, h);
    col(LINE); SDL_RenderDrawLine(R, 0, y0, SCREEN_W, y0);
    char b[48];
    const int cbw = 44, cgap = 8, cqw = 64, centre_l = SCREEN_W / 2 - (2 * cbw + cgap + cgap + cqw) / 2;
    for (int k = 0; dm && k < 2; k++) mixer_side_mouse(k, y0, centre_l);
    for (int k = 0; !dm && k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        Col dc = DECKC[k];
        int left = k == 0;
        /* from the screen edge inwards: VOL, level meter, HI MID LOW, labels */
        const int o_fx = 12, o_vx = 32, o_eq = 48, o_lab = 114;
        int fx = left ? o_fx : SCREEN_W - o_fx - 14;
        int vx = left ? o_vx : SCREEN_W - o_vx - 6;
        int ty = y0 + 8, th = 82;
        col(BG); fill(fx, ty, 14, th); col(LINE); frame(fx, ty, 14, th);
        int fh = (int)(d->volume * (th - 4));
        col(dc); fill(fx + 2, ty + th - 2 - fh, 10, fh);
        text_c(F_BOLD, 13, fx + 7.f, ty + th + 1, DIM, "VOL");
        pick_mark(k, MX_VOL, fx + 7, ty - 6);
        static const char *BL[3] = { "HI", "MID", "LOW" };
        for (int bnd = 0; bnd < 3; bnd++) {                 /* same HI-MID-LOW order on both sides */
            int slot = left ? bnd : 2 - bnd;
            int ex = left ? o_eq + slot * 22 : SCREEN_W - o_eq - slot * 22 - 12;
            eq_bar(ex, ty, 12, th, d->eq[bnd], d->eq_kill[bnd], dc, BL[bnd]);
            pick_mark(k, MX_HI + bnd, ex + 6, ty - 6);
        }
        /* vu, decays in the UI */
        float v = g_ui.vu[k];
        float db = v > 1e-5f ? 20 * log10f(v) : -60;
        float lvl = (db + 48) / 48; if (lvl < 0) lvl = 0; if (lvl > 1) lvl = 1;
        col(BG); fill(vx, ty, 6, th);
        int segs = 16;
        for (int s = 0; s < segs; s++) {
            float on = (float)(s + 1) / segs <= lvl;
            Col c = s >= segs - 2 ? BARC : s >= segs - 5 ? LOOPC : GOOD;
            cola(c, on ? 255 : 40);
            fill(vx, ty + th - (s + 1) * (th / segs), 6, th / segs - 1);
        }
        /* labels */
        int lx = left ? o_lab : SCREEN_W - o_lab;
        snprintf(b, sizeof b, "CH %c  %d%%", 'A' + k, (int)lroundf(d->volume * 100));
        if (fabsf(d->trim - 0.5f) > 0.004f) {             /* TRIM, only when moved off 0 dB */
            float tg = trim_gain(d->trim);
            if (tg <= 0) snprintf(b + strlen(b), sizeof b - strlen(b), "  TRIM MUTE");
            else snprintf(b + strlen(b), sizeof b - strlen(b), "  TRIM %+.1f", 20 * log10f(tg));
        }
        if (left) text(F_SEMI, 15, lx, ty, dc, b); else text_r(F_SEMI, 15, lx, ty, dc, b);
        pick_mark(k, MX_TRIM, left ? lx - 6 : lx + 6, ty + 6);   /* no TRIM bar here: the mark beside the CH line */
        int live = fx_label(b, sizeof b, k, d->fx_amt);
        Col fc = live ? TEXT : FAINT;
        if (d->hpf_lock) {
            char hb[24]; snprintf(hb, sizeof hb, "  +HPF %d", (int)g_eng.hpf_hz);
            if (d->fx_amt[0] < 0.05f && d->fx_amt[1] < 0.05f) snprintf(b, sizeof b, "HPF LOCK %d", (int)g_eng.hpf_hz);
            else strncat(b, hb, sizeof b - strlen(b) - 1);
            fc = HPFC;
        }
        if (left) text(F_SEMI, 15, lx, ty + 22, fc, b); else text_r(F_SEMI, 15, lx, ty + 22, fc, b);
        snprintf(b, sizeof b, "LOOP %s%g", d->loop_beats < 1 ? "1/" : "", d->loop_beats < 1 ? 1 / d->loop_beats : d->loop_beats);
        if (left) text(F_SEMI, 15, lx, ty + 44, d->loop_on ? LOOPC : FAINT, b); else text_r(F_SEMI, 15, lx, ty + 44, d->loop_on ? LOOPC : FAINT, b);
        snprintf(b, sizeof b, "KEY LOCK %s", d->keylock ? "ON" : "OFF");
        if (left) text(F_SEMI, 15, lx, ty + 66, d->keylock ? MTC : FAINT, b); else text_r(F_SEMI, 15, lx, ty + 66, d->keylock ? MTC : FAINT, b);
    }
    /* crossfader */
    int xw = SCREEN_W - 500, xx = (SCREEN_W - xw) / 2, xy = y0 + 64;
    if (ui_mouse_ui()) {                              /* desktop: the Library and Settings icons, QUANT beside them */
        const int bw = cbw, bh = 30, gap = cgap, qw = cqw, by = y0 + 5;
        int x = centre_l;
        btn_box(x, by, bw, bh, TEXT, 0); icon_library(x + bw / 2.f, by + bh / 2.f, TEXT);
        hit(HIT_LIBRARY, 0, x, by - 3, bw + gap / 2, bh + 6);
        x += bw + gap;
        btn_box(x, by, bw, bh, TEXT, 0); icon_gear(x + bw / 2.f, by + bh / 2.f, TEXT, BG);
        hit(HIT_SETTINGS, 0, x - gap / 2, by - 3, bw + gap / 2, bh + 6);
        x += bw + gap;
        text_c(F_BOLD, 17, x + qw / 2.f, by + 6, g_eng.quantize ? BARC : TEXT, "QUANT");   /* red on, white off */
        if (dm) hit(HIT_QUANT, 0, x - gap / 2, by - 3, qw, bh + 6);
        if (atomic_load(&g_smp_loaded) > 0) {        /* only with samples */
            snprintf(b, sizeof b, "BANK %d", g_smp_bank + 1);
            text(F_SEMI, 13, x + qw + 4, by + 9, DIM, b);
        }
    } else {
        snprintf(b, sizeof b, "CROSSFADER \xC2\xB7 %s", XCURVE_NAMES[g_eng.xcurve]);
        text_c(F_SEMI, 13, SCREEN_W / 2, y0 + 8, FAINT, b);
        snprintf(b, sizeof b, "QUANTIZE %s", g_eng.quantize ? "ON" : "OFF");
        if (atomic_load(&g_smp_loaded) > 0)          /* only with samples, so the screen is unchanged without */
            snprintf(b + strlen(b), sizeof b - strlen(b), "  \xC2\xB7  BANK %d", g_smp_bank + 1);
        text_c(F_SEMI, 13, SCREEN_W / 2, y0 + 26, g_eng.quantize ? DIM : FAINT, b);
    }
    col(BG); fill(xx, xy - 3, xw, 6);
    col(FAINT); vline(xx + xw / 2, xy - 8, xy + 8);
    text(F_BOLD, 17, xx - 18, xy - 11, DECKC[0], "A");
    text(F_BOLD, 17, xx + xw + 8, xy - 11, DECKC[1], "B");
    int kx = xx + (int)(g_eng.xfade * xw);
    if (dm) hit(HIT_XFADER, 0, xx - 14, xy - 17, xw + 28, 34);
    col(TEXT); fill(kx - 9, xy - 16, 18, 32);
    if (mapping_pickup_waiting(ACT_XFADER)) { col(LOOPC); fill(kx - 2, xy - 12, 4, 24); }   /* waits for the controller */
    else { col(BG); fill(kx - 1, xy - 12, 2, 24); }
    /* Beat FX: one quiet line under the crossfader -- a light, effect, beat, target deck(s).
     * Off: dim; on: lit; off with an echo / reverb tail still ringing: the light outlined in colour */
    {
        int on = g_eng.bfx_on, tail = !on && (fx_beat_busy(&g_eng.deck[0].bfx) || fx_beat_busy(&g_eng.deck[1].bfx));
        int rt = g_eng.bfx_route & 3; if (!rt) rt = 3;
        const char *lab = "BEAT FX", *ef = FX_SHORT[g_eng.bfx_type], *bt = BFX_BEAT_NAMES[g_eng.bfx_beat];
        const int px = 13, gap = 8, by = y0 + 84;
        float wl = text_w(F_SEMI, px, lab), we = text_w(F_BOLD, px, ef), wb = text_w(F_SEMI, px, bt);
        float wa = text_w(F_BOLD, px, "A"), wp = text_w(F_SEMI, px, "+"), wB = text_w(F_BOLD, px, "B");
        float wr = rt == 3 ? wa + wp + wB : rt == 1 ? wa : wB;
        float tw = 10 + gap + wl + gap + we + gap + wb + gap + wr;
        float x = SCREEN_W / 2.f - tw / 2;
        int lit = on || tail;                         /* a ringing tail reads as live too */
        Col lc = lit ? LOOPC : DIM, vc = lit ? TEXT : DIM;
        if (on) { col(LOOPC); fill((int)x, by + 3, 10, 10); }
        else { col(tail ? LOOPC : DIM); frame((int)x, by + 3, 10, 10); if (!tail) frame((int)x + 1, by + 4, 8, 8); }
        x += 10 + gap;
        text(F_SEMI, px, x, by, lc, lab); x += wl + gap;
        text(F_BOLD, px, x, by, vc, ef); x += we + gap;
        text(F_SEMI, px, x, by, vc, bt); x += wb + gap;
        Col ca = lit ? DECKC[0] : DIM, cb = lit ? DECKC[1] : DIM;
        if (rt & 1) { text(F_BOLD, px, x, by, ca, "A"); x += wa; }
        if (rt == 3) { text(F_SEMI, px, x, by, vc, "+"); x += wp; }
        if (rt & 2) text(F_BOLD, px, x, by, cb, "B");
    }
    /* load / diagnostics */
    float sw = 0;
    if (g_set.show_stats) {
        snprintf(b, sizeof b, "DSP %d%%  %d Hz  %.0f fps", (int)(g_eng.cb_load * 100), g_eng.rate, g_ui.fps);
        text_c(F_SEMI, 13, SCREEN_W / 2, y0 + h - 18, FAINT, b);
        sw = text_w(F_SEMI, 13, b);
    }
    /* master limiter, the line under BEAT FX (left of the diagnostics when they show): dim while
     * it has nothing to do, lit with the reduction in dB while it turns the master down */
    {
        const int px = 13, ly = y0 + h - 18, vw = 46;     /* vw: room for "-12.3 dB", so nothing moves */
        float db = g_set.limiter ? g_ui.lim_db : 0;
        int lit = db >= 0.1f;
        const char *lab = g_set.limiter ? "LIMIT" : "LIMIT OFF";
        float wl = text_w(F_SEMI, px, lab), tw = 18 + wl + 8 + vw;
        float x = (float)(int)(sw > 0 ? SCREEN_W / 2.f - sw / 2 - 12 - tw : SCREEN_W / 2.f - (18 + wl) / 2);
        Col lc = db >= 6 ? BARC : LOOPC;                  /* 6 dB and more: time to turn the trims down */
        if (lit) { col(lc); fill((int)x, ly + 3, 10, 10); } else { col(g_set.limiter ? DIM : FAINT); frame((int)x, ly + 3, 10, 10); }
        text(F_SEMI, px, x + 18, ly, lit ? lc : FAINT, lab);
        if (lit) { snprintf(b, sizeof b, "-%.1f dB", db); text(F_BOLD, px, x + 26 + wl, ly, TEXT, b); }
    }
}

/* ---- hint bar -------------------------------------------------------------------
 * Two lines at the bottom of every screen. On the deck screen they are built
 * from the live button mapping (both layers), so they follow any remap. Labels
 * are the gamepad buttons, or the keyboard keys when the keyboard was used
 * last (g_ui.kb_hints). Fixed screens use templates: @Y, @L1, @SEL, @START,
 * @DPAD, ... become button or key names; [ ... ] is shown on a gamepad only
 * (sticks). */
static const char *const KB_KEY[B_COUNT] = {
    [B_A] = "L", [B_B] = "K", [B_X] = "S", [B_Y] = "A", [B_L1] = "Q", [B_R1] = "O",
    [B_L2] = "W", [B_R2] = "P", [B_SELECT] = "SHIFT", [B_START] = "ENTER", [B_L3] = "Z",
    [B_R3] = "M", [B_UP] = "UP", [B_DOWN] = "DOWN", [B_LEFT] = "LEFT", [B_RIGHT] = "RIGHT",
};
/* a button's name as the user would press it: the keyboard key after a key press, else the pad
 * button. Keyboard hotkeys OFF: only the arrows and Enter act from the keyboard, so the other
 * buttons keep their controller names */
static const char *btn_label(int b) {
    if (!g_ui.kb_hints) return BNAME[b];
    if (!g_set.kb_hotkeys && b != B_START && b != B_UP && b != B_DOWN && b != B_LEFT && b != B_RIGHT) return BNAME[b];
    return KB_KEY[b];
}
const char *ui_btn(int b) { return b >= 0 && b < B_COUNT ? btn_label(b) : ""; }

/* a pair of buttons, first for deck A / left / up, second for deck B / right / down */
static void pair_label(int b1, int b2, char *o, size_t n) {
    const char *dp = g_ui.kb_hints ? "ARROWS" : "D-PAD";
    if (b1 == B_LEFT && b2 == B_RIGHT) snprintf(o, n, "%s L/R", dp);
    else if (b1 == B_UP && b2 == B_DOWN) snprintf(o, n, "%s U/D", dp);
    else snprintf(o, n, "%s/%s", btn_label(b1), btn_label(b2));
}

static void hint_expand(const char *t, char *o, size_t n) {
    static const struct { const char *tok; int b; } TOK[] = {
        { "@START", B_START }, { "@SEL", B_SELECT }, { "@L1", B_L1 }, { "@L2", B_L2 }, { "@L3", B_L3 },
        { "@R1", B_R1 }, { "@R2", B_R2 }, { "@R3", B_R3 }, { "@UP", B_UP }, { "@DOWN", B_DOWN },
        { "@LEFT", B_LEFT }, { "@RIGHT", B_RIGHT }, { "@A", B_A }, { "@B", B_B }, { "@X", B_X }, { "@Y", B_Y },
    };
    size_t k = 0;
    while (*t && k + 1 < n) {
        if (*t == '[' || *t == ']') {
            if (*t == '[' && g_ui.kb_hints) { while (*t && *t != ']') t++; }
            if (*t) t++;
            continue;
        }
        if (*t == '{' || *t == '}') {                  /* { ... }: on the keyboard only */
            if (*t == '{' && !g_ui.kb_hints) { while (*t && *t != '}') t++; }
            if (*t) t++;
            continue;
        }
        if (*t == '@') {
            const char *w = NULL; size_t tl = 0;
            if (!strncmp(t, "@DPAD", 5)) { w = g_ui.kb_hints ? "ARROWS" : "D-PAD"; tl = 5; }
            else if (!strncmp(t, "@SELECT", 7)) { w = btn_label(B_SELECT); tl = 7; }
            else for (size_t q = 0; q < sizeof TOK / sizeof TOK[0]; q++)
                if (!strncmp(t, TOK[q].tok, strlen(TOK[q].tok))) { w = btn_label(TOK[q].b); tl = strlen(TOK[q].tok); break; }
            if (w) { while (*w && k + 1 < n) o[k++] = *w++; t += tl; continue; }
        }
        o[k++] = *t++;
    }
    o[k] = 0;
}

/* deck functions (A action; B is the same + offset) with their short names */
static const struct { int a; const char *name; int extra; } HINT_DECK[] = {
    { ACT_A_CUE, "cue", 0 }, { ACT_A_PLAY, "play", 0 }, { ACT_A_SYNC, "sync", 0 }, { ACT_A_LOOP, "loop", 0 },
    { ACT_A_LOOP_X2, "loop x2", 0 }, { ACT_A_LOOP_HALF, "loop \xC3\xB7" "2", 0 }, { ACT_A_KEYLOCK, "key lock", 0 },
    { ACT_A_HPF, "HPF lock", 0 }, { ACT_A_PFL, "phones", 0 }, { ACT_A_KILL_HI, "kill HI", 0 },
    { ACT_A_KILL_MID, "kill MID", 0 }, { ACT_A_KILL_LOW, "kill LOW", 0 }, { ACT_A_EQ_RESET, "EQ flat", 0 },
    { ACT_A_TEMPO0, "tempo 0", 1 }, { ACT_A_JUMP_FWD, "+16", 1 }, { ACT_A_JUMP_BACK, "-16", 1 },
    { ACT_A_KEY_UP, "key +", 1 }, { ACT_A_KEY_DOWN, "key -", 1 }, { ACT_A_KEY_RESET, "key 0", 1 }, { ACT_A_KEY_SYNC, "key sync", 1 },
    { ACT_A_JUMP_FWD_8, "+8", 1 }, { ACT_A_JUMP_BACK_8, "-8", 1 }, { ACT_A_SYNC_RESET, "reset sync", 1 },
    { ACT_A_BPM_UP, "tempo +1 BPM", 1 }, { ACT_A_BPM_DOWN, "-1 BPM", 1 },
};
/* deck-less functions: pairs share a name, singles carry their own */
static const struct { int a1, a2; const char *pair, *n1, *n2; } HINT_GLOB[] = {
    { ACT_XF_LEFT, ACT_XF_RIGHT, "xfade", "xfade A", "xfade B" },
    { ACT_XF_A, ACT_XF_B, "cut", "cut A", "cut B" },
    { ACT_XF_CENTRE, 0, NULL, "centre", NULL },
    { ACT_ZOOM_IN, ACT_ZOOM_OUT, "zoom", "zoom +", "zoom -" },
    { ACT_QUANTIZE, 0, NULL, "quantize", NULL },
    { ACT_SMP_BANK_PREV, ACT_SMP_BANK_NEXT, "bank", "bank -", "bank +" },
    { ACT_SMP_STOP_ALL, 0, NULL, "samples off", NULL },
    { ACT_CRATE_PREV, ACT_CRATE_NEXT, "crate", "crate -", "crate +" },
};

static int btn_for(int layer, int act) {           /* first button with this action, -1 none */
    if (act <= 0) return -1;
    for (int b = 0; b < B_COUNT; b++) if (g_pad_map[layer][b] == act) return b;
    return -1;
}
static void hcat(char *o, size_t n, const char *sep, const char *item) {
    if (o[0]) strncat(o, sep, n - strlen(o) - 1);
    strncat(o, item, n - strlen(o) - 1);
}

static void deck_hints(int layer, char *l1, char *l2, size_t n) {
    const int off = ACT_B_CUE - ACT_A_CUE, nd = (int)(sizeof HINT_DECK / sizeof HINT_DECK[0]);
    char it[96], ga[300] = "", gb[300] = "";
    l1[0] = l2[0] = 0;
    for (int i = 0; i < nd; i++) {
        int ba = btn_for(layer, HINT_DECK[i].a), bb = btn_for(layer, HINT_DECK[i].a + off);
        if (ba < 0 && bb < 0) continue;
        int pair = layer == 1 || HINT_DECK[i].extra;          /* SELECT layer and extras: "Y/B key lock" */
        if (pair && ba >= 0 && bb >= 0) {
            char pl[40]; pair_label(ba, bb, pl, sizeof pl);
            snprintf(it, sizeof it, "%s %s", pl, HINT_DECK[i].name);
            hcat(HINT_DECK[i].extra ? l2 : l1, n, "   ", it);
        } else if (pair) {
            snprintf(it, sizeof it, "%s %s %s", btn_label(ba >= 0 ? ba : bb), HINT_DECK[i].name, ba >= 0 ? "A" : "B");
            hcat(HINT_DECK[i].extra ? l2 : l1, n, "   ", it);
        } else {
            if (ba >= 0) { snprintf(it, sizeof it, "%s %s", btn_label(ba), HINT_DECK[i].name); hcat(ga, sizeof ga, "  ", it); }
            if (bb >= 0) { snprintf(it, sizeof it, "%s %s", btn_label(bb), HINT_DECK[i].name); hcat(gb, sizeof gb, "  ", it); }
        }
    }
    if (ga[0] || gb[0]) {                                   /* normal layer: "A:  Y cue ...   B:  B cue ..." */
        char d[640];
        snprintf(d, sizeof d, "%s%s%s%s%s", ga[0] ? "A:  " : "", ga, ga[0] && gb[0] ? "      " : "", gb[0] ? "B:  " : "", gb);
        char rest[600]; snprintf(rest, sizeof rest, "%s", l1); snprintf(l1, n, "%s", d);
        if (rest[0]) hcat(l1, n, "   ", rest);
    }
    /* line 2: sticks (gamepad only), deck-less functions, extras, browse */
    char g[600] = "";
    if (!g_ui.kb_hints) snprintf(g, sizeof g, layer ? "sticks L/R tempo  U/D volume" : "sticks L/R jog  U/D FX  (+SELECT: backspin / FX lock)");
    for (size_t i = 0; i < sizeof HINT_GLOB / sizeof HINT_GLOB[0]; i++) {
        int b1 = btn_for(layer, HINT_GLOB[i].a1), b2 = HINT_GLOB[i].a2 ? btn_for(layer, HINT_GLOB[i].a2) : -1;
        if (b1 >= 0 && b2 >= 0) { char pl[40]; pair_label(b1, b2, pl, sizeof pl); snprintf(it, sizeof it, "%s %s", pl, HINT_GLOB[i].pair); hcat(g, sizeof g, "   ", it); }
        else {
            if (b1 >= 0) { snprintf(it, sizeof it, "%s %s", btn_label(b1), HINT_GLOB[i].n1); hcat(g, sizeof g, "   ", it); }
            if (b2 >= 0) { snprintf(it, sizeof it, "%s %s", btn_label(b2), HINT_GLOB[i].n2); hcat(g, sizeof g, "   ", it); }
        }
    }
    if (l2[0]) hcat(g, sizeof g, "   ", l2);
    int bb = btn_for(layer, ACT_BROWSER);
    if (bb >= 0) { snprintf(it, sizeof it, "%s browse", btn_label(bb)); hcat(g, sizeof g, "   ", it); }
    if (!layer) { snprintf(it, sizeof it, "hold %s", btn_label(B_SELECT)); hcat(g, sizeof g, "   ", it); }
    snprintf(l2, n, "%s%s", layer ? (g_ui.kb_hints ? "SHIFT+  " : "SEL+  ") : "", g);
    if (layer) { char t[640]; snprintf(t, sizeof t, "%s%s", g_ui.kb_hints ? "SHIFT+  " : "SEL+  ", l1); snprintf(l1, n, "%s", t); }
}

static void draw_hints(int y0) {
    col(BG); fill(0, y0, SCREEN_W, SCREEN_H - y0);
    col(LINE); SDL_RenderDrawLine(R, 0, y0, SCREEN_W, y0);
    /* The two lines only change with the screen, the SELECT layer, the input
     * device or the mapping: build and measure them only then. */
    int screen = g_ed.open && !g_ui.settings ? 1 : g_ui.settings ? 2 + g_ui.sub : g_ui.browser ? 7 : 8;
    uint32_t key = 2166136261u;
    int parts[6] = { screen, g_ui.select_held, g_ui.kb_hints, SCREEN_W, g_set.kb_hotkeys, map_keys_mode() };
    for (int i = 0; i < 6; i++) { key ^= (uint32_t)parts[i]; key *= 16777619u; }
    if (screen == 8) for (int i = 0; i < 2 * B_COUNT; i++) { key ^= (uint32_t)g_pad_map[i / B_COUNT][i % B_COUNT]; key *= 16777619u; }
    static uint32_t ckey; static int cfs, cvalid; static float cw[2]; static char l1[640], l2[640];
    if (!cvalid || key != ckey) {
    const char *t1, *t2;
    static const char OFF2[] = "Keyboard hotkeys OFF: only the arrows, Enter and Esc work here    F4 Settings    F1 keyboard map";
    if (screen == 3 && map_keys_mode()) {             /* the mapping page, no gamepad: the keys as key_event() takes them here */
        t1 = g_set.kb_hotkeys ? "UP / DOWN choose    S MIDI learn    A twice clear MIDI" : "ARROWS UP / DOWN choose    ENTER or ESC back (saves)";
        t2 = g_set.kb_hotkeys ? "Q / O page    K, ENTER or ESC back (saves)    F1 keyboard map" : OFF2;
    } else if (g_ui.kb_hints && !g_set.kb_hotkeys && screen != 8) {   /* the keyboard, hotkeys off: what main.c key_event() lets through */
        t2 = OFF2;
        if (screen == 1) t1 = "ARROWS LEFT / RIGHT move grid  UP / DOWN BPM    ENTER play / stop    ESC back";
        else if (screen == 3) t1 = "ARROWS UP / DOWN choose    ENTER or ESC back (saves)";
        else if (screen == 5) t1 = "ARROWS UP / DOWN scroll    ENTER or ESC back";
        else if (screen >= 2 && screen <= 6) t1 = "ARROWS UP / DOWN choose    LEFT / RIGHT change    ENTER or ESC back (saves)";
        else t1 = "ARROWS UP / DOWN select    LEFT / RIGHT folder up / open    ENTER or ESC close";
    } else if (g_ed.open && !g_ui.settings) {
        if (g_ui.select_held) {
            t1 = "@SEL+  @Y snap to the kicks    @L1 tap BPM    @L2 / @R2 BPM \xC3\xB7" "2 / x2    @A round BPM    @UP / @DOWN zoom";
            t2 = "@SEL+  @B undo all changes    @X back to automatic grid    @START quit";
        } else {
            t1 = "@DPAD L/R move grid  U/D BPM   @Y beat on playhead   @A beat 1 here   @X metronome";
            t2 = "[sticks scrub   ]@L1/@R1 1 bar   @L2/@R2 16 bars   @START play   @B back   hold @SELECT";
        }
    } else if (g_ui.settings && g_ui.sub == 1) {
        t1 = "@UP / @DOWN choose    @A assign a pad button    @X MIDI learn    @Y clear";
        t2 = "@L1 / @R1 page    @B back (saves)    @SELECT + @START quit";
    } else if (g_ui.settings && g_ui.sub == 3) {
        t1 = "@UP / @DOWN scroll";
        t2 = "@B back    @SELECT + @START quit";
    } else if (g_ui.settings && g_ui.sub == 4) {
        t1 = "@UP / @DOWN choose    @LEFT / @RIGHT change (applies at once)";
        t2 = "@B back (saves)    @SELECT + @START quit";
    } else if (g_ui.settings && g_ui.sub == 2) {
        t1 = "@UP / @DOWN choose    @LEFT / @RIGHT change (applies at once)";
        t2 = "@B back (saves)    @SELECT + @START quit";
    } else if (g_ui.settings) {
        t1 = "@DPAD @UP / @DOWN choose    @LEFT / @RIGHT change (applies live)";
        t2 = "@B or @R2 back to BROWSE (saves)    @SELECT + @START quit";
    } else if (g_ui.browser) {
        t1 = "@DPAD[ / L-STICK] select    @LEFT / @RIGHT folder up / open    @L1 / @R1 page    @Y / @B load A / B";
        t2 = "{SHIFT+@LEFT / @RIGHT load A / B    }@X / @A play A / B    @L2 GRID EDITOR    @R2 SETTINGS    @START close    @SELECT + @START quit";
    } else {
        deck_hints(g_ui.select_held ? 1 : 0, l1, l2, sizeof l1);
        t1 = t2 = NULL;
    }
    if (t1) { hint_expand(t1, l1, sizeof l1); hint_expand(t2, l2, sizeof l2); }
    cfs = text_w(F_SEMI, 15, l1) > SCREEN_W - 8 || text_w(F_SEMI, 15, l2) > SCREEN_W - 8 ? 13 : 15;
    cw[0] = text_w(F_SEMI, cfs, l1); cw[1] = text_w(F_SEMI, cfs, l2);
    ckey = key; cvalid = 1;
    }
    int fs = cfs;
    Col c = g_ui.select_held ? LOOPC : DIM;
    for (int k = 0; k < 2; k++) {
        const char *l = k ? l2 : l1; float y = y0 + (k ? 23 : 4);
        float w = cw[k];
        if (w <= SCREEN_W - 8) text_c(F_SEMI, fs, SCREEN_W / 2, y, c, l);
        else text_fit(F_SEMI, fs, 4, y, SCREEN_W - 8, c, l);   /* very long custom mapping: cut */
    }
}

/* ---- F1: the keyboard map ------------------------------------------------------------
 * The deck window's keys (KEY_LAYOUT, main.c) on a drawn keyboard, named as the user's
 * layout prints them (the keys are physical positions). Over everything, until F1 / Esc. */
static void key_label(int sc, char *o, size_t n) {
    const char *k = SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)sc));   /* a static buffer: copy at once */
    snprintf(o, n, "%s", k && k[0] ? k : SDL_GetScancodeName((SDL_Scancode)sc));
}
static void draw_keymap(void) {
    static const int ROWS[4][11] = {
        { SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0 },
        { SDL_SCANCODE_Q, SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T, SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I, SDL_SCANCODE_O, SDL_SCANCODE_P },
        { SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_SEMICOLON },
        { SDL_SCANCODE_Z, SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B, SDL_SCANCODE_N, SDL_SCANCODE_M, SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH },
    };
    static const float STAGGER[4] = { 0, 0.5f, 0.75f, 1.25f };
    char lb[32];
    cola(BG, 242); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 50);
    text(F_BOLD, 24, 14, 10, TEXT, "KEYBOARD");
    text_r(F_SEMI, 15, SCREEN_W - 14, 17, DIM, "F1 or Esc closes");
    int on = g_set.kb_hotkeys;                        /* the switch: Enter or a click (main.c), also Settings > Keyboard hotkeys */
    {
        const char *sw = on ? "HOTKEYS ON" : "HOTKEYS OFF";
        int bw = text_w(F_BOLD, 17, sw) + 28, bx = (SCREEN_W - bw) / 2, by = 9, bh = 32;
        g_ui.keymap_btn[0] = bx; g_ui.keymap_btn[1] = by; g_ui.keymap_btn[2] = bw; g_ui.keymap_btn[3] = bh;
        col(on ? GOOD : CUEC); fill(bx, by, bw, bh);
        text_c(F_BOLD, 17, bx + bw / 2.f, by + 6, BG, sw);
        text_c(F_SEMI, 15, SCREEN_W / 2.f, 58, on ? DIM : CUEC, on
            ? "Enter or click the switch: hotkeys off (the decks then ignore the keyboard)"
            : "The keys below do nothing now.  Enter or click the switch to turn them on  (or Settings > Keyboard hotkeys)");
    }
    int kw = (int)((SCREEN_W - 32) / 11.5f); if (kw > 78) kw = 78;
    int kh = kw * 9 / 10, gap = kw / 14 + 2, y0 = 112;
    float x0 = (SCREEN_W - 11.25f * kw) / 2;
    text(F_BOLD, 17, x0, y0 - 28, DECKC[0], "DECK A");
    text_r(F_BOLD, 17, x0 + 11.25f * kw - gap, y0 - 28, DECKC[1], "DECK B");
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < 10; i++) {
            int sc = ROWS[r][i], x = (int)(x0 + (STAGGER[r] + i) * kw), y = y0 + r * (kh + gap), w = kw - gap, h = kh;
            const KeyBind *kb = NULL;
            for (int j = 0; j < KEY_LAYOUT_N; j++) if (KEY_LAYOUT[j].sc == sc && !KEY_LAYOUT[j].shift) kb = &KEY_LAYOUT[j];
            int dk = kb ? action_deck(kb->act) : -1;
            Col c = !kb || !on ? LINE : dk >= 0 ? DECKC[dk] : TEXT;
            col(PANEL); fill(x, y, w, h);
            col(c); frame(x, y, w, h);
            if (kb && on) fill(x, y, w, 3);
            key_label(sc, lb, sizeof lb);
            text_c(F_BOLD, kh > 60 ? 22 : 18, x + w / 2.f, y + h * 0.16f, kb && on ? TEXT : FAINT, lb);
            if (kb) {
                int px = kw >= 70 ? 14 : 13;
                while (px > 8 && text_w(F_SEMI, px, kb->cap) > w - 6) px--;
                text_c(F_SEMI, px, x + w / 2.f, y + h - px - 9, !on ? FAINT : dk >= 0 ? DECKC[dk] : DIM, kb->cap);
            }
        }
    static const char *const LEGEND[][2] = {
        { "LEFT / RIGHT", "crossfader (hold slides)" }, { "UP / DOWN", "waveform zoom" },
        { "SHIFT + LEFT / RIGHT", "load the selected song to A / B (library window too)" },
        { "SHIFT + UP", "quantize on / off" }, { "SHIFT + DOWN", "crossfader to the centre" },
        { "ENTER", "BROWSE" }, { "F4", "Settings open / close (hotkeys on or off)" },
        { "F2 / F3", "library window on / off, switch window" },
        { "CTRL + F", "search the library" }, { "F11", "full screen" }, { "ESC", "back (never quits)" },
    };
    int ly = y0 + 4 * (kh + gap) + 18, lh = SCREEN_H >= 700 ? 26 : 22, fs = SCREEN_W >= 900 ? 16 : 14;
    int n = (int)(sizeof LEGEND / sizeof LEGEND[0]), half = (n + 1) / 2, colw = (SCREEN_W - 28) / 2;
    int two = SCREEN_W >= 1000;                       /* wide: two columns */
    for (int i = 0; i < n; i++) {
        int cx = two && i >= half ? 14 + colw : 14, cy = ly + (two ? i % half : i) * lh;
        if (cy > SCREEN_H - 2 * lh) break;
        int live = on || i >= 6;                      /* OFF: F4, F2 / F3, Ctrl+F, F11 and Esc still work */
        text(F_BOLD, fs, cx + 8, cy, live ? TEXT : FAINT, LEGEND[i][0]);
        text_fit(F_SEMI, fs, cx + 8 + (two ? 200 : 190), cy, (two ? colw : SCREEN_W - 28) - 210, live ? DIM : FAINT, LEGEND[i][1]);
    }
    text_c(F_SEMI, 13, SCREEN_W / 2, SCREEN_H - 26, FAINT, on
        ? "Hold CUE or a hot cue to hear it, let go to go back. Menus and BROWSE keep the keys in their hint bar."
        : "Hotkeys OFF: F4 opens Settings; in BROWSE, Settings and the grid editor only the arrows, Enter and Esc work.");
}

/* ---- browser ----------------------------------------------------------- */

static void draw_browser(void) {
    col(BG); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 50);
    text(F_BOLD, 24, 14, 10, TEXT, "BROWSE");
    const int bk = back_button("CLOSE", 50);
    char b[256];
    int pending = 0;
    for (int i = 0; i < g_lib.n; i++) if (g_lib.e[i].kind == LIB_TRACK && g_lib.e[i].state == 0 && !g_lib.e[i].missing) pending++;
    char nd[40] = "";
    if (g_lib.ndirs) snprintf(nd, sizeof nd, "%d folder%s \xC2\xB7 ", g_lib.ndirs, g_lib.ndirs == 1 ? "" : "s");
    if (pending && !atomic_load(&g_lib.done)) snprintf(b, sizeof b, "%s%d tracks \xC2\xB7 analysing %d", nd, g_lib.ntracks, pending);
    else if (g_lib.nmissing) snprintf(b, sizeof b, "%d tracks \xC2\xB7 %d missing", g_lib.ntracks, g_lib.nmissing);
    else snprintf(b, sizeof b, "%s%d tracks", nd, g_lib.ntracks);
    text_r(F_SEMI, 17, SCREEN_W - 14 - bk, 8, DIM, b);
    int list = g_lib.src == LIBSRC_LIST;                 /* a crate: its name instead of a folder */
    if (list) { char cn[300]; snprintf(cn, sizeof cn, "CRATE  %.250s", g_lib.src_name); text_fit(F_SEMI, 13, 120, 30, SCREEN_W - 134 - bk, FAINT, cn); }
    else text_fit(F_SEMI, 13, 120, 30, SCREEN_W - 134 - bk, FAINT, g_lib.root[0] ? g_lib.root : "all drives");

    if (g_lib.n == 0 && list) {
        text_c(F_SEMI, 20, SCREEN_W / 2, SCREEN_H / 2 - 80, TEXT, "This crate is empty");
        text_c(F_SEMI, 15, SCREEN_W / 2, SCREEN_H / 2 - 46, DIM, "Add songs in the library window (F2)");
        draw_hints(SCREEN_H - 44);
        return;
    }
    if (g_lib.n == 0) {
        text_c(F_SEMI, 20, SCREEN_W / 2, SCREEN_H / 2 - 80, TEXT, "No music found");
        snprintf(b, sizeof b, "Copy MP3, FLAC or WAV files into %s", g_lib.root[0] ? g_lib.root : "a folder");
        text_c(F_SEMI, 15, SCREEN_W / 2, SCREEN_H / 2 - 46, DIM, b);
        draw_hints(SCREEN_H - 44);
        return;
    }
    const int row_h = 50, top = 54, rows = (SCREEN_H - 44 - top) / row_h;
    /* ratings (ratings_file): five stars left of the BPM; the titles give up the room, so only from 600 px */
    const int rate_on = (ratings_on() || myrate_count() > 0) && SCREEN_W >= 600, star_h = 13, star_r = SCREEN_W - 112;
    const int tx = 20;                                  /* tracks: no deck-marker column (Redwave) */
    const int tw = SCREEN_W - 200 - (rate_on ? 57 : 0) + (62 - tx);
    if (g_ui.sel < 0) g_ui.sel = 0;
    if (g_ui.sel >= g_lib.n) g_ui.sel = g_lib.n - 1;
    if (g_ui.sel < g_ui.scroll) g_ui.scroll = g_ui.sel;
    if (g_ui.sel >= g_ui.scroll + rows) g_ui.scroll = g_ui.sel - rows + 1;
    for (int r = 0; r < rows; r++) {
        int i = g_ui.scroll + r;
        if (i >= g_lib.n) break;
        LibEntry *e = &g_lib.e[i];
        int y = top + r * row_h;
        hit(HIT_ROW, i, 0, y, SCREEN_W - 8, row_h);
        if (i == g_ui.sel) { col(SELC); fill(0, y, SCREEN_W - 8, row_h - 2); col(TEXT); fill(0, y, 4, row_h - 2); }
        else { col(PANEL); fill(0, y + row_h - 2, SCREEN_W - 8, 1); }
        if (e->kind != LIB_TRACK) {                      /* the parent folder, or a sub-folder */
            col(i == g_ui.sel ? TEXT : DIM);
            if (e->kind == LIB_UP) {                     /* an arrow pointing up */
                for (int k = 0; k < 11; k++) fill(33 - k, y + 12 + k, 2 * k + 1, 1);
                fill(29, y + 23, 9, 12);
            } else {                                     /* a folder */
                fill(20, y + 15, 12, 4); fill(20, y + 18, 28, 17);
                col(i == g_ui.sel ? SELC : BG); fill(22, y + 21, 24, 12);
            }
            text_fit(F_SEMI, 20, 62, y + 4, SCREEN_W - 90, TEXT, e->title);
            if (e->artist[0]) text_fit(F_SEMI, 15, 62, y + 28, SCREEN_W - 90, DIM, e->artist);
            continue;
        }
        if (e->missing) {                                /* a crate's track that is not on disk */
            text_fit(F_SEMI, 20, tx, y + 4, SCREEN_W - 200, FAINT, e->title);
            text_fit(F_SEMI, 15, tx, y + 28, SCREEN_W - 200, FAINT, e->artist);
            text_r(F_BOLD, 15, SCREEN_W - 20, y + 8, CUEC, "MISSING");
            continue;
        }
        /* played this session (15 s on air): greyed names instead of a marker */
        int played = nowplaying_was_played(e->path) && i != g_ui.sel;
        text_fit(F_SEMI, 20, tx, y + 4, tw, played ? FAINT : TEXT, e->title);
        text_fit(F_SEMI, 15, tx, y + 28, SCREEN_W - 200 + (62 - tx), played ? FAINT : DIM, e->artist);
        Rating rt;
        if (rate_on && rating_shown(e->artist, e->title, &rt) && rt.votes > 0) {   /* the file's stars, else own; unrated: no stars at all */
            float sx = star_r - ui_stars_w(star_h);
            stars(sx, y + 9, star_h, rt.halves, STAR_ON, i == g_ui.sel ? DIM : LINE);
            if (rt.certified) { col(STAR_ON); fill((int)sx + 1, y + 26, (int)ui_stars_w(star_h) - 2, 1); }   /* certified: a thin gold line under them */
        }
        if (e->state == 1) { snprintf(b, sizeof b, "%.2f", e->bpm); text_r(F_BOLD, 24, SCREEN_W - 20, y + 4, played ? FAINT : TEXT, b); }
        else if (e->state == 0) text_r(F_SEMI, 17, SCREEN_W - 20, y + 8, FAINT, "\xE2\x80\xA6");
        else text_r(F_SEMI, 15, SCREEN_W - 20, y + 8, FAINT, "no tempo");
        if (e->duration > 0) {
            snprintf(b, sizeof b, "%d:%02d", (int)(e->duration / 60), (int)e->duration % 60);
            text_r(F_SEMI, 15, SCREEN_W - 20, y + 30, DIM, b);
        }
        const char *ks = e->key_id ? key_text(e->key_id) : e->key;
        if (ks[0]) text_r(F_SEMI, 15, SCREEN_W - 74, y + 30, DIM, ks);
        if (e->user_grid) { float gx = SCREEN_W - 122 - (ks[0] ? text_w(F_SEMI, 15, ks) + 8 : 0); text_r(F_BOLD, 13, gx, y + 31, HPFC, "GRID"); }
    }
    /* scrollbar */
    if (g_lib.n > rows) {
        int th = SCREEN_H - 44 - top, bh = th * rows / g_lib.n; if (bh < 20) bh = 20;
        int by = top + (th - bh) * g_ui.scroll / (g_lib.n - rows);
        col(LINE); fill(SCREEN_W - 6, top, 4, th);
        col(DIM); fill(SCREEN_W - 6, by, 4, bh);
    }
    draw_hints(SCREEN_H - 44);
}

/* ---- grid editor ------------------------------------------------------- */

/* three small fixed windows across the track (20 / 50 / 80 %): if the BPM is
 * right, the grid lines sit on the hits in all three */
#define DW g_dw                 /* 228 at 720 */
#define DWMAX 640
#define DH 120
#define DSPAN 1.5                 /* seconds across a window */
typedef struct { SDL_Texture *tex; Uint32 px[DWMAX * DH]; const Track *t; int gen, cols; double c; } DriftTex;
static DriftTex g_dt[3];

/* Window centres: near 20 / 50 / 80 % of the track, moved (within 20 s) to
 * the stretch with the strongest kick attacks, so a breakdown never fills a
 * window. Low-band rises are summed from the cached waveform columns. */
static struct { const Track *t; int cols; double len; double c[3]; } g_dc;
static void drift_centres(const Track *t, double len) {
    int cols = atomic_load_explicit(&((Track *)t)->wave_cols, memory_order_acquire);
    if (g_dc.t == t && g_dc.cols == cols && fabs(g_dc.len - len) < 0.5) return;
    g_dc.t = t; g_dc.cols = cols; g_dc.len = len;
    static const double FR[3] = { 0.2, 0.5, 0.8 };
    const int half = (int)(DSPAN / 2 * WAVE_CPS), reach = (int)(20 * WAVE_CPS);
    static double pre[150 * 42 + 8];             /* 41 s of columns at WAVE_CPS 150 */
    for (int i = 0; i < 3; i++) {
        int tc = (int)(len * FR[i] * WAVE_CPS);
        int lo = tc - reach - half, hi = tc + reach + half;
        if (lo < 1) lo = 1; if (hi > cols - 1) hi = cols - 1;
        g_dc.c[i] = len * FR[i];
        if (hi - lo < 2 * half + 2) continue;
        pre[0] = 0;
        for (int c = lo; c < hi; c++) {
            int d = (int)t->wave[c * NBANDS] - (int)t->wave[(c - 1) * NBANDS];
            pre[c - lo + 1] = pre[c - lo] + (d > 0 ? d : 0);
        }
        double best = -1; int bc = tc;
        for (int c = lo + half; c < hi - half; c += 5) {
            double sc = pre[c + half - lo] - pre[c - half - lo];
            sc *= 1.0 - 0.3 * fabs((double)(c - tc)) / reach;        /* prefer the mark itself */
            if (sc > best) { best = sc; bc = c; }
        }
        g_dc.c[i] = bc / WAVE_CPS;
    }
}

static void drift_window(int i, const Track *t, double len, int x0, int y0) {
    DriftTex *w = &g_dt[i];
    if (!w->tex) {
        w->tex = SDL_CreateTexture(R, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, DW, DH);
        if (w->tex) SDL_SetTextureBlendMode(w->tex, SDL_BLENDMODE_NONE);
    }
    double c = g_dc.c[i];
    int cols = atomic_load_explicit(&((Track *)t)->wave_cols, memory_order_acquire);
    if (w->t != t || w->gen != g_skin_gen || fabs(w->c - c) > 0.01 || (w->cols != cols && cols < (c + DSPAN) * WAVE_CPS + 2)) {
        double spp = DSPAN / DW;
        for (int x = 0; x < DW; x++) {
            double t0 = c + (x - DW / 2) * spp;
            int c0 = (int)floor(t0 * WAVE_CPS), c1 = (int)floor((t0 + spp) * WAVE_CPS); if (c1 <= c0) c1 = c0 + 1;
            uint8_t m[NBANDS] = { 0, 0, 0 };
            for (int k = c0 < 0 ? 0 : c0; k < c1 && k < cols; k++)
                for (int b = 0; b < NBANDS; b++) if (t->wave[k * NBANDS + b] > m[b]) m[b] = t->wave[k * NBANDS + b];
            wave_column(w->px + x, DW, DH, DH / 2, DH / 2 - 2, m, t->wave_gain);
        }
        if (w->tex) SDL_UpdateTexture(w->tex, NULL, w->px, DW * 4);
        w->t = t; w->gen = g_skin_gen; w->c = c; w->cols = cols;
    }
    SDL_Rect dst = { x0, y0, DW, DH };
    if (w->tex) SDL_RenderCopy(R, w->tex, NULL, &dst);
    if (atomic_load(&((Track *)t)->analysed) == 1 && t->bpm > 0) {
        double per = 60.0 / t->bpm, fb = t->first_beat;
        long k0 = (long)ceil((c - DSPAN / 2 - fb) / per), k1 = (long)floor((c + DSPAN / 2 - fb) / per);
        for (long k = k0; k <= k1; k++) {
            float x = (float)(x0 + DW / 2 + (fb + k * per - c) * DW / DSPAN);
            int bar = (k % 4 + 4) % 4 == 0;
            if (bar) { col(BARC); SDL_FRect l = { x - 1, (float)y0, 2, DH }; SDL_RenderFillRectF(R, &l); }
            else { cola(TEXT, 110); SDL_FRect l = { x - 0.5f, (float)y0, 1, DH }; SDL_RenderFillRectF(R, &l); }
        }
    }
    col(LINE); frame(x0 - 1, y0 - 1, DW + 2, DH + 2);
    char b[48], tm[16];
    fmt_time(tm, sizeof tm, c, 0);
    snprintf(b, sizeof b, "%d%%  %s", (int)lround(c / len * 100), tm);
    text(F_SEMI, 13, x0, y0 - 18, DIM, b);
}

static void draw_editor(void) {
    Track *t = g_ed.t;
    char b[256], tm[24], tl[24];
    col(BG); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 62);
    text(F_BOLD, 24, 14, 4, TEXT, "GRID EDITOR");
    if (!t) { draw_hints(SCREEN_H - 44); return; }
    if (t->artist[0]) snprintf(b, sizeof b, "%s - %s", t->artist, t->title); else snprintf(b, sizeof b, "%s", t->title);
    text_fit(F_SEMI, 17, 14, 36, SCREEN_W - 250, DIM, b);
    int an = atomic_load(&t->analysed);
    int grid = an == 1 && t->bpm > 0;
    if (grid) snprintf(b, sizeof b, "%.2f", t->bpm); else snprintf(b, sizeof b, an == 0 ? "..." : "--");
    text_r(F_BOLD, 30, SCREEN_W - 14, 0, TEXT, b);
    text_r(F_SEMI, 13, SCREEN_W - 14, 40, FAINT, "BPM");
    if (g_ed.user_grid) pill(SCREEN_W - 160, 40, "EDITED GRID", HPFC, BG);
    else if (grid) pill(SCREEN_W - 140, 40, "AUTO GRID", LINE, DIM);

    /* position, bar.beat, first beat */
    double pos = editor_pos(), len = (double)atomic_load(&t->frames_ready) / t->rate;
    { double wl = atomic_load(&t->wave_cols) / WAVE_CPS; if (an != 0 && wl > len) len = wl; }
    int bar, beat;
    if (editor_bar_beat(pos, &bar, &beat)) snprintf(b, sizeof b, "BAR %d . %d", bar, beat);
    else snprintf(b, sizeof b, grid ? "BEFORE BAR 1" : an == 0 ? "ANALYSING..." : "NO GRID YET");
    text(F_BOLD, 24, 14, 68, TEXT, b);
    if (grid) {
        int beat_in_bar = 0; double ph = 0;
        if (editor_bar_beat(pos, &bar, &beat)) { beat_in_bar = beat; ph = (pos - t->first_beat) * t->bpm / 60.0; ph -= floor(ph); }
        for (int i = 0; i < 4; i++) {                 /* beat lamps */
            int on = i + 1 == beat_in_bar;
            Col lc = on ? (i == 0 ? BARC : TEXT) : LINE;
            cola(lc, on ? (Uint8)(255 - 150 * ph) : 255); fill(200 + i * 26, 74, 20, 20);
        }
        snprintf(b, sizeof b, "FIRST BEAT %.3f s", t->first_beat);
        text_c(F_SEMI, 15, SCREEN_W / 2 + 80, 74, DIM, b);
    }
    fmt_time(tm, sizeof tm, pos, 0); fmt_time(tl, sizeof tl, len, 0);
    snprintf(b, sizeof b, "%s / %s", tm, tl);
    text_r(F_SEMI, 17, SCREEN_W - 14, 72, DIM, b);
    text_r(F_SEMI, 13, SCREEN_W - 14, 92, g_eng.ed_metro ? LOOPC : FAINT, g_eng.ed_metro ? "METRONOME ON" : "METRONOME OFF");

    /* main waveform */
    const int wy = 112, wh = ED_WAVE_H, cx = SCREEN_W / 2;
    if (atomic_load(&t->wave_cols) > 0) ring_draw(&g_wr[2], t, pos, g_ed.zoom, 1.0, wy);
    else { col(PANEL); fill(0, wy, SCREEN_W, wh); text_c(F_SEMI, 17, cx, wy + wh / 2 - 10, DIM, "Loading..."); }
    double pps = SCREEN_W / g_ed.zoom;
    if (grid) {
        double per = 60.0 / t->bpm, fb = t->first_beat;
        long k0 = (long)ceil((pos - cx / pps - fb) / per), k1 = (long)floor((pos + (SCREEN_W - cx) / pps - fb) / per);
        for (long k = k0; k <= k1; k++) {
            double bt = fb + k * per;
            if (bt < 0) continue;
            float x = (float)(cx + (bt - pos) * pps);
            int bi = (int)((k % 4 + 4) % 4);
            if (bi == 0) {
                col(BARC); SDL_FRect l = { x - 1, (float)wy, 2, (float)wh }; SDL_RenderFillRectF(R, &l);
                snprintf(b, sizeof b, "%ld", k / 4 + 1);
                float w = text_w(F_BOLD, 15, b) + 8;
                col(BARC); fill((int)(x + 1), wy, (int)w, 18);
                text(F_BOLD, 15, x + 5, wy, BG, b);
            } else {
                cola(TEXT, 100); SDL_FRect l = { x - 0.5f, (float)wy, 1, (float)wh }; SDL_RenderFillRectF(R, &l);
                if (pps * per > 28) { snprintf(b, sizeof b, "%d", bi + 1); text(F_SEMI, 13, x + 4, wy + 2, DIM, b); }
            }
        }
        if (g_ed.anchor >= 0) {                       /* BPM pivot */
            float ax = (float)(cx + (g_ed.anchor - pos) * pps);
            if (ax > -10 && ax < SCREEN_W + 10) {
                tri(ax - 7, wy + wh, ax + 7, wy + wh, ax, wy + wh - 10, LOOPC);
                text(F_SEMI, 13, ax + 8, wy + wh - 18, LOOPC, "PIVOT");
            }
        }
    }
    col(TEXT); fill(cx - 1, wy, 2, wh);
    tri(cx - 8, wy, cx + 8, wy, cx, wy + 9, TEXT);
    snprintf(b, sizeof b, "ZOOM %g s", g_ed.zoom);
    text_r(F_SEMI, 13, SCREEN_W - 8, wy + wh - 18, FAINT, b);
    if (!g_eng.ed_playing) text(F_BOLD, 15, 8, wy + wh - 20, DIM, "PAUSED");

    /* whole track */
    const int dy = SCREEN_H - 720;                 /* below the waveform, rows follow its height */
    double l2 = overview_strip(2, t, len, 392 + dy);
    if (len > 2) drift_centres(t, len);
    if (l2 > 0) {
        int px = 8 + (int)(pos / l2 * OVW);
        cola(BG, 150); fill(8, 392 + dy, px - 8, 32);
        for (int i = 0; i < 3; i++) { int x = 8 + (int)(g_dc.c[i] / l2 * OVW); col(LOOPC); fill(x - 1, 392 + dy + 24, 3, 8); }
        col(TEXT); fill(px - 1, 392 + dy, 2, 32);
    }

    text(F_SEMI, 13, 8, 432 + dy, FAINT, "DRIFT CHECK -- early, middle and late in the track: the lines should sit on the kicks in all three");
    if (len > 2) for (int i = 0; i < 3; i++) drift_window(i, t, len, 8 + i * (DW + 10), 472 + dy);

    /* tips */
    char tip[200];
    hint_expand(!grid ? (an == 0 ? "Analysing the track... the grid appears when it is done."
                                 : "No tempo found. Put the playhead on a kick and press @Y, then set the BPM with @UP / @DOWN.")
                      : "Playhead on a kick + @Y   \xC2\xB7   on a bar start + @A   \xC2\xB7   @UP / @DOWN until all three line up", tip, sizeof tip);
    text_c(F_SEMI, 15, SCREEN_W / 2, 612 + dy, DIM, tip);
    snprintf(b, sizeof b, "Saved by itself for this track only. Other tracks are not touched.");
    text_c(F_SEMI, 13, SCREEN_W / 2, 640 + dy, FAINT, b);
    draw_hints(SCREEN_H - 44);
}

/* little plot of a crossfader curve: deck A and deck B gain across the travel */
static void draw_curve(int x, int y, int w, int h, int curve) {
    col(BG); fill(x, y, w, h); col(LINE); frame(x, y, w, h);
    SDL_FPoint pa[49], pb[49];
    for (int i = 0; i <= 48; i++) {
        float t = i / 48.f, a, b; xfade_gains(curve, t, &a, &b);
        pa[i] = (SDL_FPoint){ x + 2 + t * (w - 4), y + h - 2 - a * (h - 4) };
        pb[i] = (SDL_FPoint){ x + 2 + t * (w - 4), y + h - 2 - b * (h - 4) };
    }
    col(DECKC[0]); SDL_RenderDrawLinesF(R, pa, 49);
    col(DECKC[1]); SDL_RenderDrawLinesF(R, pb, 49);
    /* thicken */
    for (int i = 0; i <= 48; i++) { pa[i].y += 1; pb[i].y += 1; }
    col(DECKC[0]); SDL_RenderDrawLinesF(R, pa, 49);
    col(DECKC[1]); SDL_RenderDrawLinesF(R, pb, 49);
}

/* ---- settings ---------------------------------------------------------- */

/* ---- settings submenus ----------------------------------------------------- */
static void list_window(int sel, int n, int rows, int *scroll) {
    if (sel < *scroll) *scroll = sel;
    if (sel >= *scroll + rows) *scroll = sel - rows + 1;
    if (*scroll > n - rows) *scroll = n - rows;
    if (*scroll < 0) *scroll = 0;
}
static void scrollbar(int top, int rows, int row_h, int n, int scroll) {
    if (n <= rows) return;
    int th = rows * row_h - 3, bh = th * rows / n, by = top + (th - bh) * scroll / (n - rows);
    col(LINE); fill(SCREEN_W - 6, top, 4, th);
    col(DIM); fill(SCREEN_W - 6, by, 4, bh);
}

/* the keys that do an action on the deck screen (main.c key_event): its KEY_LAYOUT keys, and the
 * plain arrows and Enter, which press the pad map's D-pad / START (crossfader, zoom, BROWSE) */
static void action_keys(int a, char *o, size_t n) {
    static const struct { int sc; const char *nm; } FIX[] = {
        { SDL_SCANCODE_LEFT, "LEFT" }, { SDL_SCANCODE_RIGHT, "RIGHT" }, { SDL_SCANCODE_UP, "UP" }, { SDL_SCANCODE_DOWN, "DOWN" } };
    static const struct { int b; const char *nm; } PADK[] = {
        { B_UP, "UP" }, { B_DOWN, "DOWN" }, { B_LEFT, "LEFT" }, { B_RIGHT, "RIGHT" }, { B_START, "ENTER" } };
    char k[32];
    o[0] = 0;
    for (int i = 0; i < KEY_LAYOUT_N; i++) {
        if (KEY_LAYOUT[i].act != a) continue;
        const char *nm = NULL;
        for (size_t f = 0; f < sizeof FIX / sizeof FIX[0]; f++) if (FIX[f].sc == KEY_LAYOUT[i].sc) nm = FIX[f].nm;
        if (!nm) { key_label(KEY_LAYOUT[i].sc, k, sizeof k); nm = k; }   /* as the user's layout prints it, as the F1 map */
        size_t l = strlen(o);
        snprintf(o + l, n - l, "%s%s%s", l ? " / " : "", KEY_LAYOUT[i].shift ? "SHIFT + " : "", nm);
    }
    for (size_t j = 0; j < sizeof PADK / sizeof PADK[0]; j++)
        if (g_pad_map[0][PADK[j].b] == a) { size_t l = strlen(o); snprintf(o + l, n - l, "%s%s", l ? " / " : "", PADK[j].nm); }
    if (!o[0]) snprintf(o, n, "--");
}

static void draw_mapping(void) {
    char b[200], pb[48], mb[48];
    const int keys = map_keys_mode();                 /* a computer with no gamepad: the keyboard's keys, display only */
    col(BG); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 74);
    text(F_BOLD, 24, 14, 6, TEXT, "BUTTON & MIDI MAPPING");
    const int bk = back_button("BACK", 44);
    const char *md = mapping_midi_device();
    if (md) { snprintf(b, sizeof b, "MIDI: %s", md); text_r(F_SEMI, 15, SCREEN_W - 14 - bk, 12, GOOD, b); }
    else text_r(F_SEMI, 15, SCREEN_W - 14 - bk, 12, FAINT, ui_mouse_ui() ? "MIDI: none (plug in a controller)" : "MIDI: none (plug a controller into the OTG port)");
    text(F_SEMI, 13, 22, 50, FAINT, "DECK SCREEN ACTION");
    const int kx = keys ? SCREEN_W - 212 : SCREEN_W - 200;   /* keys: 12 px clear of the selected row's MIDI box */
    text_r(F_SEMI, 13, kx, 50, FAINT, keys ? "KEYBOARD" : "PAD BUTTON");
    text_r(F_SEMI, 13, SCREEN_W - 20, 50, FAINT, "MIDI");
    const int top = 78, row_h = 42, hint_y = SCREEN_H - 44, bottom = hint_y - 20;
    /* rows, not actions: hidden actions (action_hidden) are left out of the list */
    const int nrow = mapping_menu_rows(), selrow = mapping_menu_row(g_ui.sub_sel);
    int rows = (bottom - top) / row_h; if (rows > nrow) rows = nrow;
    list_window(selrow, nrow, rows, &g_ui.sub_scroll);
    for (int r = 0; r < rows; r++) {
        int a = mapping_menu_act(g_ui.sub_scroll + r), y = top + r * row_h, sel = g_ui.sub_scroll + r == selrow;
        hit(HIT_ROW, g_ui.sub_scroll + r, 0, y, SCREEN_W - 8, row_h);
        if (sel) { col(SELC); fill(0, y, SCREEN_W - 8, row_h - 3); col(TEXT); fill(0, y, 4, row_h - 3); }
        else { col(PANEL); fill(0, y + row_h - 3, SCREEN_W - 8, 1); }
        int ty = y + (row_h - 3 - 20) / 2;
        if (a == 0) {
            text(F_BOLD, 17, 22, ty, sel ? TEXT : DIM, "RESTORE THE DEFAULT MAPPING");
            char cf[64];
            const char *ka = keys ? (g_set.kb_hotkeys ? "L" : "click") : btn_label(B_A);   /* keys: L is A here; hotkeys off: the mouse only */
            if (!g_ui.map_confirm) snprintf(cf, sizeof cf, "%s, then %s again", ka, ka);
            else if (keys && !g_set.kb_hotkeys) snprintf(cf, sizeof cf, "click again to confirm");
            else snprintf(cf, sizeof cf, "press %s again to confirm", ka);
            text_r(F_SEMI, 15, SCREEN_W - 20, ty + 1, g_ui.map_confirm ? BARC : FAINT, cf);
            continue;
        }
        int dk = action_deck(a);
        if (dk >= 0) { col(DECKC[dk]); fill(10, y + 9, 4, row_h - 21); }
        else if (a >= ACT_BFX_NEXT) { col(LOOPC); fill(10, y + 9, 4, row_h - 21); }   /* the Beat FX group */
        text_fit(F_SEMI, 17, 22, ty, SCREEN_W - 390, sel ? TEXT : DIM, action_name(a));
        int l, bt;
        if (action_continuous(a)) snprintf(pb, sizeof pb, "MIDI only");
        else if (keys) action_keys(a, pb, sizeof pb);
        else if (mapping_pad_of(a, &l, &bt)) snprintf(pb, sizeof pb, "%s%s", l ? "SELECT + " : "", BNAME[bt]);
        else snprintf(pb, sizeof pb, "--");
        midi_bind_text(&g_midi_map[a], mb, sizeof mb);
        /* keyboard column: dimmed while the hotkeys are off (then no key works on the deck screen) */
        Col kc = action_continuous(a) || (keys && (!g_set.kb_hotkeys || !strcmp(pb, "--"))) ? FAINT : sel ? DECKC[dk >= 0 ? dk : 0] : TEXT;
        if (sel && ui_mouse_ui()) {                       /* the mouse: the columns become buttons (the keys: text only), and a clear button */
            const int bh = row_h - 9, by = y + 3, cw = 34, mw = 150, pw = 150;
            int cx = SCREEN_W - 8 - cw, mx = cx - 6 - mw, pxb = mx - 6 - pw;
            if (keys) text_r(F_BOLD, 17, kx, ty, kc, pb);
            else btn_box(pxb, by, pw, bh, TEXT, 0);
            btn_box(mx, by, mw, bh, TEXT, 0); btn_box(cx, by, cw, bh, TEXT, 0);
            if (!keys) text_fit(F_BOLD, 15, pxb + 8, by + (bh - 17) / 2.f, pw - 16, action_continuous(a) ? FAINT : DECKC[dk >= 0 ? dk : 0], pb);
            text_fit(F_SEMI, 15, mx + 8, by + (bh - 17) / 2.f, mw - 16, g_midi_map[a].type ? TEXT : FAINT, g_midi_map[a].type ? mb : "MIDI LEARN");
            col(DIM); for (int q = -5; q <= 5; q++) { fill(cx + cw / 2 + q - 1, by + bh / 2 + q - 1, 2, 2); fill(cx + cw / 2 + q - 1, by + bh / 2 - q - 1, 2, 2); }   /* an x */
            if (!keys) hit(HIT_MAP_PAD, a, pxb, y, pw, row_h);
            hit(HIT_MAP_MIDI, a, mx, y, mw, row_h); hit(HIT_MAP_CLEAR, a, cx, y, cw, row_h);
            continue;
        }
        text_r(F_BOLD, 17, kx, ty, kc, pb);
        text_r(F_SEMI, 15, SCREEN_W - 20, ty + 1, g_midi_map[a].type ? TEXT : FAINT, mb);
    }
    scrollbar(top, rows, row_h, nrow, g_ui.sub_scroll);
    snprintf(b, sizeof b, "%d / %d   \xC2\xB7   saved to data/mapping.conf   \xC2\xB7   %s", selrow + 1, nrow,
             keys ? (g_set.kb_hotkeys ? "the keys are fixed: F1 shows them" : "keyboard hotkeys OFF: deck keys do nothing (F1)")
             : !g_ui.kb_hints ? "SELECT + START always quits" : g_set.kb_hotkeys ? "SHIFT + ENTER always quits" : "SELECT + START (controller) always quits");
    text_c(F_SEMI, 13, SCREEN_W / 2, bottom + 2, FAINT, b);
    /* waiting for a button / a MIDI control */
    int learn = mapping_midi_learning();
    if (g_ui.map_wait || learn > 0) {
        int a = g_ui.map_wait ? g_ui.sub_sel : learn;
        const int py = SCREEN_H / 2 - 110;          /* 250 at 720 */
        hit(HIT_CANCEL, 0, 0, 0, SCREEN_W, SCREEN_H);
        cola(BG, 235); fill(40, py, SCREEN_W - 80, 170);
        col(DECKC[action_deck(a) >= 0 ? action_deck(a) : 0]); frame(40, py, SCREEN_W - 80, 170);
        text_c(F_BOLD, 24, SCREEN_W / 2, py + 20, TEXT, action_name(a));
        if (g_ui.map_wait) {
            int left = (int)(g_ui.map_wait_until - SDL_GetTicks()) / 1000 + 1;
            text_c(F_SEMI, 20, SCREEN_W / 2, py + 64, LOOPC, "Press the pad button for it");
            snprintf(b, sizeof b, "hold %s for the SELECT layer   \xC2\xB7   %d s", btn_label(B_SELECT), left);
            text_c(F_SEMI, 15, SCREEN_W / 2, py + 100, DIM, b);
        } else {
            snprintf(b, sizeof b, "Move a control on %s", md ? md : "your MIDI device");
            text_c(F_SEMI, 20, SCREEN_W / 2, py + 64, LOOPC, b);
            text_c(F_SEMI, 15, SCREEN_W / 2, py + 100, DIM, ui_mouse_ui() ? "a key / pad (note) or a fader / knob (CC)   \xC2\xB7   a click or any pad button cancels"
                                                                          : "a key / pad (note) or a fader / knob (CC)   \xC2\xB7   any pad button cancels");
        }
    }
    draw_hints(hint_y);
}

static void draw_audio(void) {
    char b[300];
    col(BG); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 50);
    text(F_BOLD, 24, 14, 10, TEXT, "AUDIO ROUTING & HEADPHONE CUE");
    back_button("BACK", 50);
    /* rows shrink on short screens so the status panel (~100 px) still fits */
    const int top = 56, avail = (SCREEN_H - 44 - 8 - 100 - top) / NAUDIO, row_h = avail < 50 ? (avail < 36 ? 36 : avail) : 50;
    for (int i = 0; i < NAUDIO; i++) {
        int y = top + i * row_h, sel = i == g_ui.sub_sel;
        hit(HIT_ROW, i, 0, y, SCREEN_W, row_h);
        if (sel) { col(SELC); fill(0, y, SCREEN_W, row_h - 3); col(TEXT); fill(0, y, 4, row_h - 3); }
        else { col(PANEL); fill(0, y + row_h - 3, SCREEN_W, 1); }
        if (i == 3 || i == 4) { col(DECKC[i - 3]); fill(10, y + 10, 4, row_h - 23); }
        int ty = y + (row_h - 3 - 24) / 2;
        text(F_SEMI, 20, 22, ty, sel ? TEXT : DIM, audio_row_name(i));
        audio_row_value(i, b, sizeof b);
        float vx = SCREEN_W - 50;
        text_fit(F_BOLD, 17, vx - text_w(F_BOLD, 17, b) < 300 ? 300 : vx - text_w(F_BOLD, 17, b), ty + 2, vx - 300, sel ? DECKC[0] : TEXT, b);
        if (sel) { text(F_BOLD, 20, 278, ty, DIM, "<"); text(F_BOLD, 20, vx + 14, ty, DIM, ">");
                   hit(HIT_DEC, i, 262, y, 40, row_h); hit(HIT_INC, i, (int)vx + 2, y, SCREEN_W - (int)vx - 2, row_h); }
    }
    /* what is actually open, and what the mode means */
    int y = top + NAUDIO * row_h + 8;
    col(PANEL); fill(8, y, SCREEN_W - 16, SCREEN_H - 44 - y - 8);
    if (g_eng.dev) snprintf(b, sizeof b, "Master now on: %s  \xC2\xB7  %d ch  \xC2\xB7  %d Hz", g_eng.dev_name[0] ? g_eng.dev_name : "system default", g_eng.out_channels, g_eng.rate);
    else snprintf(b, sizeof b, "No audio output open -- check log.txt");
    text_fit(F_SEMI, 15, 20, y + 8, SCREEN_W - 40, g_eng.dev ? GOOD : BARC, b);
    static const char *EXPL[NOUTMODES] = {
        "One output, as before. The headphone cue is not sent anywhere.",
        "One jack + a stereo-to-two-mono splitter: left = master (speakers), right = headphones.",
        "A 4-channel DJ interface on the OTG port: outputs 1-2 master, 3-4 headphones.",
        "Master on one output, headphones on another -- e.g. the jack and a USB DAC.",
    };
    text_fit(F_SEMI, 15, 20, y + 30, SCREEN_W - 40, TEXT, EXPL[g_eng.out_mode]);
    if (g_eng.out_mode != OUT_STEREO) {
        /* what the headphones hear right now: master until a deck cue is pressed */
        const char *hear = !g_eng.pfl[0] && !g_eng.pfl[1] ? (g_eng.hp_auto ? "MASTER (no deck cue on)" : "nothing (no deck cue on)")
                         : g_eng.pfl[0] && g_eng.pfl[1] ? "CUE A + B" : g_eng.pfl[0] ? "CUE A" : "CUE B";
        if (g_eng.out_mode == OUT_TWO && !g_eng.cue_dev) snprintf(b, sizeof b, "Headphone output not open -- pick a second device above");
        else if (g_eng.out_mode == OUT_TWO) snprintf(b, sizeof b, "Headphones on %s  \xC2\xB7  hearing %s", g_eng.cue_name[0] ? g_eng.cue_name : "system default", hear);
        else snprintf(b, sizeof b, "Headphones hearing %s", hear);
        text_fit(F_SEMI, 15, 20, y + 52, SCREEN_W - 40, g_eng.out_mode == OUT_TWO && !g_eng.cue_dev ? LOOPC : GOOD, b);
    }
    static char devs[300]; static Uint32 devs_at;        /* the device list, refreshed once a second */
    if (!devs_at || SDL_GetTicks() - devs_at > 1000) {
        int n = SDL_GetNumAudioDevices(0);
        snprintf(devs, sizeof devs, "%d output%s found", n, n == 1 ? "" : "s");
        for (int k = 0; k < n && k < 3; k++) { const char *nm = SDL_GetAudioDeviceName(k, 0); if (nm) { strncat(devs, k ? ", " : ": ", sizeof devs - strlen(devs) - 1); strncat(devs, nm, sizeof devs - strlen(devs) - 1); } }
        devs_at = SDL_GetTicks();
    }
    text_fit(F_SEMI, 13, 20, y + 76, SCREEN_W - 40, FAINT, devs);
    draw_hints(SCREEN_H - 44);
}

/* ---- credits (Settings > Credits) ----------------------------------------------
 * One entry per line: 'H' heading, 'T' title line, 'L' library name, 'D' detail,
 * 'M' a notice line (bright, shrinks to fit).
 * Keep this list in step with THIRD_PARTY.md when a library is added. */
static const char *const CREDITS[] = {
    "T" APP_NAME " " OD2_VERSION,
    "DTwo-deck DJ app for live streaming, built on decks4all",
    "H",
    "HMODIFIED VERSION",
    "M" APP_NAME " -- a modified version of decks4all by Kim Schultz (kimschultz.com.br)",
    "MModified by Aika, 2026",
    "DLicence: GPL-3.0-or-later (see LICENSE)  \xC2\xB7  changes: CHANGES-REDWAVE.md",
    "DNot affiliated with or endorsed by the original author",
    "H",
    "HDECKS4ALL CREATED BY",
    "LKim Schultz",
    "D@kimschultz.jpg  \xC2\xB7  kimschultz.com.br",
    "H",
    "HLIBRARIES",
    "LSDL2 -- Simple DirectMedia Layer",
    "DSam Lantinga and the SDL contributors  \xC2\xB7  zlib licence",
    "DWindow, graphics, audio output, gamepads, keyboard",
    "Ldr_mp3, dr_flac, dr_wav  (dr_libs)",
    "DDavid Reid  \xC2\xB7  public domain (Unlicense) or MIT-0",
    "DMP3, FLAC, WAV and AIFF decoding",
    "LRubber Band Library 4.0.0",
    "DChris Cannam, Particular Programs Ltd  \xC2\xB7  GPL-2.0-or-later",
    "DKey lock and key shift",
    "Lstb_truetype",
    "DSean Barrett  \xC2\xB7  public domain or MIT",
    "DFont rendering",
    "Lstb_image_write",
    "DSean Barrett  \xC2\xB7  public domain or MIT",
    "DScreenshots in the offline test mode",
    "H",
    "HFONT",
    "LBarlow Condensed",
    "DJeremy Tribby  \xC2\xB7  SIL Open Font License 1.1",
    "H",
    "HPLATFORM",
    "LPortMaster",
    "DThe PortMaster team  \xC2\xB7  launcher and gptokeyb on handhelds",
    "LALSA raw MIDI  \xC2\xB7  Windows MIDI (WinMM)  \xC2\xB7  CoreMIDI",
    "DThe operating systems' own MIDI input, no extra libraries",
    "H",
    "DFull licence texts: THIRD_PARTY.md and LICENSE.font-barlow.txt",
};
#define NCREDITS ((int)(sizeof CREDITS / sizeof CREDITS[0]))

static void draw_credits(void) {
    col(BG); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 48);
    text(F_BOLD, 24, 14, 10, TEXT, "CREDITS");
    back_button("BACK", 48);
    const int top = 64, bottom = SCREEN_H - 52, lh = 30;
    int rows = (bottom - top) / lh, maxs = NCREDITS - rows; if (maxs < 0) maxs = 0;
    if (g_ui.sub_scroll > maxs) g_ui.sub_scroll = maxs;
    for (int i = 0; i < rows && g_ui.sub_scroll + i < NCREDITS; i++) {
        const char *c = CREDITS[g_ui.sub_scroll + i];
        int y = top + i * lh;
        switch (c[0]) {
        case 'T': text(F_BOLD, 24, 22, y, TEXT, c + 1); break;
        case 'H': if (c[1]) { text(F_BOLD, 15, 22, y + 8, LOOPC, c + 1); col(LINE); fill(22, y + 27, SCREEN_W - 44, 1); } break;
        case 'L': text(F_SEMI, 20, 22, y + 2, TEXT, c + 1); break;
        case 'M': text_fit(F_SEMI, 17, 22, y + 4, SCREEN_W - 44, TEXT, c + 1); break;
        default:  text_fit(F_SEMI, 15, 34, y + 5, SCREEN_W - 56, DIM, c + 1); break;
        }
    }
    if (maxs > 0) {
        int th = rows * lh, bh = th * rows / NCREDITS, by = top + (th - bh) * g_ui.sub_scroll / maxs;
        col(LINE); fill(SCREEN_W - 6, top, 4, th); col(DIM); fill(SCREEN_W - 6, by, 4, bh);
    }
    draw_hints(SCREEN_H - 44);
}

/* Settings > Effects: the filter knob / stick FX of each deck, and the Beat FX unit */
static void draw_effects(void) {
    char b[160];
    col(BG); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 50);
    text(F_BOLD, 24, 14, 10, TEXT, "EFFECTS");
    back_button("BACK", 50);
    const int desk = plat_desktop();                 /* desktop: filter knobs; handheld: the sticks */
    /* two groups with a small heading each; rows shrink on short screens */
    const int top = 56, head = 26, avail = (SCREEN_H - 44 - 8 - 96 - top - 2 * head) / NEFFECTS;
    const int row_h = avail < 46 ? (avail < 34 ? 34 : avail) : 46;
    int y = top;
    for (int i = 0; i < NEFFECTS; i++) {
        if (i == 0 || i == 4) {
            text(F_SEMI, 15, 22, y + 5, DIM, i == 0 ? (desk ? "FILTER KNOBS (CFX)  \xC2\xB7  two effects per knob, centre = off" : "STICK FX  \xC2\xB7  stick up / down")
                                                     : "BEAT FX  \xC2\xB7  one unit for deck A, B or both (the channel switch)");
            y += head;
        }
        int sel = i == g_ui.sub_sel;
        hit(HIT_ROW, i, 0, y, SCREEN_W, row_h);
        if (sel) { col(SELC); fill(0, y, SCREEN_W, row_h - 3); col(TEXT); fill(0, y, 4, row_h - 3); }
        else { col(PANEL); fill(0, y + row_h - 3, SCREEN_W, 1); }
        if (i < 4) { col(DECKC[i / 2]); fill(10, y + 9, 4, row_h - 21); }
        else { col(LOOPC); fill(10, y + 9, 4, row_h - 21); }
        int ty = y + (row_h - 3 - 24) / 2;
        text(F_SEMI, 20, 22, ty, sel ? TEXT : DIM, effects_row_name(i));
        effects_row_value(i, b, sizeof b);
        float vw = text_w(F_BOLD, 20, b);
        int vx = SCREEN_W - 50;
        text_r(F_BOLD, 20, vx, ty, sel ? (i < 4 ? DECKC[i / 2] : LOOPC) : TEXT, b);
        if (sel) { text(F_BOLD, 20, vx - vw - 26, ty, DIM, "<"); text(F_BOLD, 20, vx + 14, ty, DIM, ">");
                   hit(HIT_DEC, i, (int)(vx - vw) - 40, y, 38, row_h); hit(HIT_INC, i, vx + 2, y, SCREEN_W - vx - 2, row_h); }
        y += row_h;
    }
    /* how the Beat FX section works */
    y += 8;
    int ph = SCREEN_H - 44 - y - 8; if (ph > 4 * 21 + 14) ph = 4 * 21 + 14;
    if (ph > 40) {
        col(PANEL); fill(8, y, SCREEN_W - 16, ph);
        static const char *L[4] = {
            "FX SELECT next effect (SHIFT: previous)  \xC2\xB7  BEAT LEFT / RIGHT 1/4 .. 4 beats",
            "LEVEL / DEPTH wet / dry  \xC2\xB7  ON / OFF  \xC2\xB7  SHIFT + ON / OFF: RELEASE FX (no tail)",
            "Echo and reverb ring out after OFF while tails are ON.",
            "Start values apply at start; changing one here also sets the unit now.",
        };
        for (int k = 0; k < 4 && 8 + k * 21 + 18 < ph; k++) text_fit(F_SEMI, 15, 20, y + 8 + k * 21, SCREEN_W - 40, k < 2 ? TEXT : DIM, L[k]);
    }
    draw_hints(SCREEN_H - 44);
}

static void draw_settings(void) {
    if (g_ui.sub == 1) { draw_mapping(); return; }
    if (g_ui.sub == 2) { draw_audio(); return; }
    if (g_ui.sub == 3) { draw_credits(); return; }
    if (g_ui.sub == 4) { draw_effects(); return; }
    col(BG); fill(0, 0, SCREEN_W, SCREEN_H);
    col(PANEL); fill(0, 0, SCREEN_W, 50);
    text(F_BOLD, 24, 14, 10, TEXT, "SETTINGS");
    const int bk = back_button("CLOSE", 50);
    text_r(F_SEMI, 15, SCREEN_W - 14 - bk, 16, DIM, APP_NAME " " OD2_VERSION);
    /* A scrolling list: the visible row count comes from the screen height,
     * so other resolutions only change how many rows show at once. */
    const int top = 56, row_h = 52, hint_y = SCREEN_H - 44, bottom = hint_y - 22;
    int rows = (bottom - top) / row_h; if (rows < 1) rows = 1; if (rows > NSETTINGS) rows = NSETTINGS;
    if (g_ui.set_sel < g_ui.set_scroll) g_ui.set_scroll = g_ui.set_sel;
    if (g_ui.set_sel >= g_ui.set_scroll + rows) g_ui.set_scroll = g_ui.set_sel - rows + 1;
    if (g_ui.set_scroll > NSETTINGS - rows) g_ui.set_scroll = NSETTINGS - rows;
    if (g_ui.set_scroll < 0) g_ui.set_scroll = 0;
    char b[64];
    for (int r = 0; r < rows; r++) {
        int i = g_ui.set_scroll + r;
        int y = top + r * row_h, sel = i == g_ui.set_sel;
        hit(HIT_ROW, i, 0, y, SCREEN_W - 8, row_h);
        if (sel) { col(SELC); fill(0, y, SCREEN_W, row_h - 3); col(TEXT); fill(0, y, 4, row_h - 3); }
        else { col(PANEL); fill(0, y + row_h - 3, SCREEN_W, 1); }
        int ty = y + (row_h - 3 - 24) / 2;
        text(F_SEMI, 20, 22, ty, sel ? TEXT : DIM, settings_name(i));
        settings_value(i, b, sizeof b);
        float vw = text_w(F_BOLD, 20, b);
        Col vc = sel ? DECKC[0] : TEXT;
        int vx = SCREEN_W - 50;
        text_r(F_BOLD, 20, vx, ty, vc, b);
        if (sel) { text(F_BOLD, 20, vx - vw - 26, ty, DIM, "<"); text(F_BOLD, 20, vx + 14, ty, DIM, ">");
                   if (i < SET_EFFECTS) { hit(HIT_DEC, i, (int)(vx - vw) - 40, y, 38, row_h); hit(HIT_INC, i, vx + 2, y, SCREEN_W - 8 - vx - 2, row_h); } }
        if (i == 0) {                                   /* skin swatches */
            const Skin *s = &SKINS[g_set.skin];
            Col sw[5] = { s->deck[0], s->deck[1], s->wlow, s->wmid, s->whigh };
            for (int k = 0; k < 5; k++) { col(sw[k]); fill(300 + k * 22, y + 14, 18, 18); col(LINE); frame(300 + k * 22, y + 14, 18, 18); }
        }
        if (i == 9) draw_curve(300, y + 5, 110, row_h - 12, g_set.xcurve);
        if (i == SET_EFFECTS || i == SET_MAPPING || i == SET_AUDIO || i == SET_CREDITS) { col(LINE); fill(10, y + 10, 4, row_h - 23); }
    }
    /* scrollbar + position */
    if (NSETTINGS > rows) {
        int th = rows * row_h - 3, bh = th * rows / NSETTINGS;
        int by = top + (th - bh) * g_ui.set_scroll / (NSETTINGS - rows);
        col(LINE); fill(SCREEN_W - 6, top, 4, th);
        col(DIM); fill(SCREEN_W - 6, by, 4, bh);
    }
    snprintf(b, sizeof b, "%d / %d   \xC2\xB7   saved to data/settings.conf", g_ui.set_sel + 1, NSETTINGS);
    text_c(F_SEMI, 13, SCREEN_W / 2, bottom + 3, FAINT, b);
    draw_hints(hint_y);
}

/* ---- frame --------------------------------------------------------------- */

void ui_draw(SDL_Renderer *r) {
    if (R != r) { R = r; }
    g_nhit = 0;
    double now = now_seconds();
    for (int k = 0; k < 2; k++) {
        const Deck *d = &g_eng.deck[k];
        g_disp[k] = d->track ? deck_display_pos(k, now) / d->track->rate : 0;
    }
    col(BG); SDL_RenderClear(R);
    const int dm = ui_deck_mouse(), rh = dm ? DROW_H : 0;
    wave_layout(dm);
    if (g_ui.settings) { draw_settings(); }
    else if (g_ed.open) { draw_editor(); }
    else if (g_ui.browser) { draw_browser(); }
    else {
        /* rows top to bottom; the two waveforms share the spare height
         * (at 720: 0, 76, 112, 287, 315, 492, 526, 604; no hint bar). The decks by mouse:
         * a 34 px button row under header A and over header B, the waveforms 34 px lower
         * (0, 76 row, 110, 146, 287, 315, 458, 492 row, 526, 604) */
        const int wh = WAVE_H, ya = 112 + rh, yp = ya + wh + 2, yb = yp + 28, yo = yb + wh + 4;
        draw_header(&g_eng.deck[0], 0);
        if (dm) draw_deck_row(&g_eng.deck[0], 76);
        draw_overview(&g_eng.deck[0], 76 + rh);
        draw_wave(&g_eng.deck[0], ya, wh);
        draw_phase(yp);
        draw_wave(&g_eng.deck[1], yb, wh);
        draw_overview(&g_eng.deck[1], yo);
        if (dm) draw_deck_row(&g_eng.deck[1], yo + 34);
        draw_header(&g_eng.deck[1], yo + 34 + rh);
        draw_mixer(yo + 112 + rh);
        g_split_y = yp + 13; g_mixer_y = yo + 112 + rh;
        draw_drop(&g_eng.deck[0], ya, wh);
        draw_drop(&g_eng.deck[1], yb, wh);
    }
    text_flush();                                   /* everything above lies over text */
    if (g_ui.keymap) { draw_keymap(); text_flush(); }
    if (g_ui.toast[0] && SDL_GetTicks() < g_ui.toast_until) {
        float w = text_w(F_SEMI, 20, g_ui.toast) + 40;
        int x = (int)((SCREEN_W - w) / 2), y = 112 + rh + WAVE_H - 10;   /* over the phase row (275 at 720) */
        cola(PANEL, 240); fill(x, y, (int)w, 50);
        col(LINE); frame(x, y, (int)w, 50);
        text_c(F_SEMI, 20, SCREEN_W / 2, y + 12, TEXT, g_ui.toast);
    }
    text_flush();
    if (g_ui.show_pad_debug && g_ui.pad_debug[0]) {
        cola(BG, 220); fill(0, 0, SCREEN_W, 22);
        text(F_SEMI, 15, 6, 2, LOOPC, g_ui.pad_debug);
    }
    text_flush();
}

/* ---- small drawing API for other windows (helper.c) ------------------------
 * The helper window draws with the same fonts and skin colours on its own
 * renderer: ui_target_push() points the drawing helpers at that renderer and
 * its atlas, ui_target_pop() flushes the text batch and points them back. */
static SDL_Renderer *g_saved_R;
static SDL_Texture  *g_saved_atlas;
static int           g_pushed;
void ui_target_push(SDL_Renderer *r, SDL_Texture *atlas) {
    text_flush();
    if (!g_pushed) { g_saved_R = R; g_saved_atlas = g_atlas; g_pushed = 1; }
    R = r; g_atlas = atlas;
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
}
void ui_target_pop(void) {
    text_flush();
    if (g_pushed) { R = g_saved_R; g_atlas = g_saved_atlas; g_pushed = 0; }
}
UiCol ui_color(int which) {
    switch (which) {
    case UC_BG: return BG;       case UC_PANEL: return PANEL; case UC_LINE: return LINE;
    case UC_TEXT: return TEXT;   case UC_DIM: return DIM;     case UC_FAINT: return FAINT;
    case UC_DECK_A: return DECKC[0]; case UC_DECK_B: return DECKC[1];
    case UC_SEL: return SELC;    case UC_GOOD: return GOOD;   case UC_LOOP: return LOOPC;
    case UC_CUE: return CUEC;    case UC_HPF: return HPFC;    case UC_BAR: return BARC;
    }
    return TEXT;
}
void  ui_fill(int x, int y, int w, int h, UiCol c) { col(c); fill(x, y, w, h); }
void  ui_frame(int x, int y, int w, int h, UiCol c) { col(c); frame(x, y, w, h); }
float ui_text(int bold, int px, float x, float y, UiCol c, const char *s) { return text(bold ? F_BOLD : F_SEMI, px, x, y, c, s); }
float ui_text_w(int bold, int px, const char *s) { return text_w(bold ? F_BOLD : F_SEMI, px, s); }
void  ui_text_fit(int bold, int px, float x, float y, float maxw, UiCol c, const char *s) {
    if (maxw > 4) text_fit(bold ? F_BOLD : F_SEMI, px, x, y, maxw, c, s);
}
void  ui_text_flush(void) { text_flush(); }
float ui_stars(float x, float y, float h, int halves, UiCol off) { Col o = { off.r, off.g, off.b, off.a }; return stars(x, y, h, halves, STAR_ON, o); }
float ui_stars_col(float x, float y, float h, int halves, UiCol on, UiCol off) {
    Col a = { on.r, on.g, on.b, on.a }, o = { off.r, off.g, off.b, off.a };
    return stars(x, y, h, halves, a, o);
}
float ui_stars_w(float h) { return 5 * (h + 2) - 2; }
int   ui_skin_gen(void) { return g_skin_gen; }
