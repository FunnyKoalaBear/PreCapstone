#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "scanner_gui.hpp"


namespace {
    using G = TFT_GFX;

    // --- Colors (scanner_ui.ino)
    constexpr uint16_t C_BG       = G::color565(77, 77, 77);      // #4D4D4D Workspace Grey
    constexpr uint16_t C_HEADER   = G::color565(26, 84, 197);    // #E5AB3A Mustard Header
    constexpr uint16_t C_PANEL_BG = G::color565(247, 247, 247);   // #F7F7F7 Modal Right Panej
    constexpr uint16_t C_WHITE    = 0xFFFF;                       // Blueprint Left Pane
    constexpr uint16_t C_BLACK    = 0x0000;
    constexpr uint16_t C_CORAL    = G::color565(240, 84, 79);     // #F0544F Order ID / Dates
    constexpr uint16_t C_TEXT     = G::color565(9, 9, 9);         // #090909 Main Text
    constexpr uint16_t C_GREEN    = G::color565(5, 150, 105);     // emerald-600 Line Progress past
    constexpr uint16_t C_GREY     = G::color565(212, 212, 216);   // neutral-300 Line Progress future
    constexpr uint16_t C_HEADER_L = G::color565(245, 245, 245);   // logo panel, as on the Setter
    constexpr uint16_t C_LOGO     = G::color565(51, 51, 51);      // logo, as on the Setter

    constexpr int HEADER_H = 48;
    constexpr int LOGO_W = 156;     // light panel behind the logo, as on the Setter
    constexpr int LOGO_DY = -6;     // the Setter's logo sits lower in its 54 px header; -6 centres it in this 48 px one


    // IxZOQ logo, the same shapes as the Setter's draw_logo() (SetterUI.ino), moved up by LOGO_DY
    void draw_logo(CANVAS &g)
    {
        const uint16_t c = C_LOGO;
        const int d = LOGO_DY;
        g.fill_rect(10, 14 + d, 6, 31, c);
        g.thick_line(22, 22 + d, 41, 45 + d, 5, c);
        g.thick_line(41, 22 + d, 22, 45 + d, 5, c);
        g.fill_rect(50, 14 + d, 28, 5, c);
        g.thick_line(75, 17 + d, 53, 42 + d, 6, c);
        g.fill_rect(50, 40 + d, 28, 5, c);
        g.fill_round_rect(85, 14 + d, 28, 31, 8, c);
        g.fill_round_rect(91, 19 + d, 16, 21, 4, C_HEADER_L);
        g.fill_round_rect(120, 14 + d, 28, 31, 8, c);
        g.fill_round_rect(126, 19 + d, 16, 21, 4, C_HEADER_L);
        g.thick_line(136, 34 + d, 150, 44 + d, 5, c);
    }


    // ---------------------------------------------------------------- text from the server

    // Moves p past one UTF-8 character
    const char *next_utf8(const char *p)
    {
        if (*p) {
            p++;
        }
        while ((static_cast<unsigned char>(*p) & 0xC0) == 0x80) {
            p++;
        }
        return p;
    }

    // Copies text (Japanese kept, ASCII upper-cased if asked) and cuts it to max_w pixels with "..",
    // never splitting a UTF-8 character
    void fit(const char *s, int font, int max_w, char *out, size_t size, bool upper = false)
    {
        strlcpy(out, s, size);
        if (upper) {
            for (char *p = out; *p; p++) {
                if (static_cast<unsigned char>(*p) < 0x80) {
                    *p = toupper(*p);
                }
            }
        }
        if (G::text_width(out, font) <= max_w) {
            return;
        }
        const int dots = G::text_width("..", font);
        size_t keep = 0;
        for (const char *p = out; *p;) {
            const char *q = next_utf8(p);
            const size_t len = q - out;
            if (len + 3 > size) {
                break;
            }
            const char saved = out[len];
            out[len] = '\0';
            const int w = G::text_width(out, font);
            out[len] = saved;
            if (w + dots > max_w) {
                break;
            }
            keep = len;
            p = q;
        }
        out[keep] = '\0';
        strlcat(out, "..", size);
    }

    const char *or_dash(const char *s)
    {
        return s[0] ? s : "-";
    }

    // "2026-12-01" -> "12/01", like the sketch's "06/30"
    void mmdd(const char *iso, char *out, size_t size)
    {
        if (strlen(iso) >= 10) {
            snprintf(out, size, "%.2s/%.2s", iso + 5, iso + 8);
        } else {
            strlcpy(out, "--/--", size);
        }
    }

    // ord.dwg: "DWG: DW-1-B" (drawing number and revision)
    void dwg_text(const scan_preview_t &o, char *out, size_t size)
    {
        if (!o.drawing[0]) {
            strlcpy(out, "-", size);
        } else if (o.revision[0]) {
            snprintf(out, size, "%s-%s", o.drawing, o.revision);
        } else {
            strlcpy(out, o.drawing, size);
        }
    }

    // ord.station: "第3工程: 切断" (the event goes on the label row)
    void station_text(const scan_preview_t &o, int max_w, char *out, size_t size)
    {
        char prefix[24], process[64];
        snprintf(prefix, sizeof(prefix), "第%d工程", o.step);
        if (!o.process[0]) {
            strlcpy(out, prefix, size);
            return;
        }
        strlcat(prefix, ": ", sizeof(prefix));
        fit(o.process, G::UI_FONT, max_w - G::text_width(prefix, G::UI_FONT), process, sizeof(process), true);
        snprintf(out, size, "%s%s", prefix, process);
    }

    // "SENT_OUT" -> "外注出し" (the dashboard's words): what a YES records at that station
    void event_text(const scan_preview_t &o, char *out, size_t size)
    {
        static const char *const NAMES[][2] = {
            {"ARRIVED", "入荷"}, {"STARTED", "開始"}, {"FINISHED", "完了"},
            {"SENT_OUT", "外注出し"}, {"RETURNED", "外注戻り"}, {"CORRECTION", "訂正"},
        };
        for (const auto &n : NAMES) {
            if (strcmp(o.event_type, n[0]) == 0) {
                strlcpy(out, n[1], size);
                return;
            }
        }
        strlcpy(out, o.event_type, size);   // unknown type: the code, underscores as spaces
        for (char *p = out; *p; p++) {
            if (*p == '_') {
                *p = ' ';
            }
        }
    }


    // ---------------------------------------------------------------- vector drawing primitives

    void fill_thick_line(G &gfx, float x0, float y0, float x1, float y1, int thickness, uint16_t color)
    {
        float dx = x1 - x0, dy = y1 - y0;
        float len = sqrtf(dx * dx + dy * dy);
        if (len < 0.1f) return;
        float nx = -dy / len * (thickness * 0.5f);
        float ny =  dx / len * (thickness * 0.5f);
        gfx.fill_triangle(roundf(x0 + nx), roundf(y0 + ny), roundf(x0 - nx), roundf(y0 - ny), roundf(x1 - nx), roundf(y1 - ny), color);
        gfx.fill_triangle(roundf(x0 + nx), roundf(y0 + ny), roundf(x1 - nx), roundf(y1 - ny), roundf(x1 + nx), roundf(y1 + ny), color);
    }


    // ---------------------------------------------------------------- Poppins vector font (scanner_ui.ino)

    // One character; gfx == nullptr only measures. Returns the advance in pixels.
    int draw_poppins_char(G *gfx, char ch, int x, int y, int h, int t, uint16_t fg, uint16_t bg)
    {
        int w = (h * 72) / 100;
        switch (ch) {
            case ' ': return h / 3;
            case ':':
                if (gfx) {
                    gfx->fill_circle(x + t/2 + 1, y + h/3, t/2 + 1, fg);
                    gfx->fill_circle(x + t/2 + 1, y + (h*3)/4, t/2 + 1, fg);
                }
                return t + 5;
            case '-':   // not in scanner_ui.ino; same glyph as SetterUI.ino, item codes need it
                if (gfx) {
                    gfx->fill_rect(x + 2, y + (h - t) / 2, w / 2, t, fg);
                }
                return w / 2 + 5;
            case '#': {
                int wHash = (h * 80) / 100;
                if (gfx) {
                    fill_thick_line(*gfx, x + wHash*0.35f, y + 1, x + wHash*0.20f, y + h - 1, t - 1, fg);
                    fill_thick_line(*gfx, x + wHash*0.75f, y + 1, x + wHash*0.60f, y + h - 1, t - 1, fg);
                    gfx->fill_rect(x + 1, y + h/3 - t/2, wHash - 2, t - 1, fg);
                    gfx->fill_rect(x + 1, y + (h*2)/3 - t/2, wHash - 2, t - 1, fg);
                }
                return wHash + 3;
            }
            case '/': {
                int wSlash = (h * 50) / 100;
                if (gfx) {
                    fill_thick_line(*gfx, x + wSlash - 2, y - 1, x + 2, y + h + 2, t, fg);
                }
                return wSlash + 3;
            }
            case 'O': case '0':
                if (gfx) {
                    gfx->fill_round_rect(x, y, w, h, w / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, h - 2*t, (w - 2*t) / 2, bg);
                }
                return w + 3;
            case 'R': {
                if (gfx) {
                    int bowlH = (h * 56) / 100;
                    gfx->fill_round_rect(x, y, w, bowlH, bowlH / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, bowlH - 2*t, (bowlH - 2*t) / 2, bg);
                    gfx->fill_rect(x + t, y + t, w/2 - t, bowlH - 2*t, bg);
                    gfx->fill_rect(x, y, t, h, fg);
                    gfx->fill_rect(x + t, y, w/2 - t, t, fg);
                    gfx->fill_rect(x + t, y + bowlH - t, w/2 - t, t, fg);
                    fill_thick_line(*gfx, x + w/2, y + bowlH - 2, x + w - 2, y + h, t, fg);
                }
                return w + 3;
            }
            case 'D':
                if (gfx) {
                    gfx->fill_round_rect(x, y, w, h, h / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, h - 2*t, (h - 2*t) / 2, bg);
                    gfx->fill_rect(x, y, w / 2, h, bg);
                    gfx->fill_rect(x, y, t, h, fg);
                    gfx->fill_rect(x, y, w / 2, t, fg);
                    gfx->fill_rect(x, y + h - t, w / 2, t, fg);
                }
                return w + 3;
            case 'E':
                if (gfx) {
                    gfx->fill_rect(x, y, t, h, fg);
                    gfx->fill_rect(x, y, w, t, fg);
                    gfx->fill_rect(x, y + (h - t)/2, w - 2, t, fg);
                    gfx->fill_rect(x, y + h - t, w, t, fg);
                }
                return w + 3;
            case '1':
                // the sketch's full-width top bar made "1" read as "7": a centred stem with a short flag
                if (gfx) {
                    gfx->fill_rect(x + w / 2, y, t, h, fg);
                    gfx->fill_rect(x + w / 6, y, w / 2 - w / 6, t, fg);
                }
                return w / 2 + t + 4;
            case '2': {
                if (gfx) {
                    int bowlH = (h * 52) / 100;
                    gfx->fill_round_rect(x, y, w, bowlH, bowlH / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, bowlH - 2*t, (bowlH - 2*t)/2, bg);
                    gfx->fill_rect(x, y + bowlH/2, w/2 + 2, bowlH/2 + 2, bg);
                    fill_thick_line(*gfx, x + w - t/2 - 1, y + bowlH/2 + 2, x + 2, y + h - t/2, t, fg);
                    gfx->fill_rect(x, y + h - t, w, t, fg);
                }
                return w + 3;
            }
            case '3': {
                if (gfx) {
                    int hHalf = (h + t) / 2, yBot = y + h - hHalf;
                    gfx->fill_round_rect(x, y, w, hHalf, hHalf / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, hHalf - 2*t, (hHalf - 2*t)/2, bg);
                    gfx->fill_round_rect(x, yBot, w, hHalf, hHalf / 2, fg);
                    gfx->fill_round_rect(x + t, yBot + t, w - 2*t, hHalf - 2*t, (hHalf - 2*t)/2, bg);
                    gfx->fill_rect(x, y + t, w/2 - 1, h - 2*t, bg);
                    gfx->fill_rect(x + w/3, y + (h - t)/2, w/3, t, fg);
                }
                return w + 3;
            }
            case '4': {
                if (gfx) {
                    int midY = y + (h * 65) / 100;
                    gfx->fill_rect(x + w - t - 3, y, t, h, fg);
                    gfx->fill_rect(x, midY, w, t, fg);
                    fill_thick_line(*gfx, x + w - t - 1, y + 2, x + 2, midY + t/2, t, fg);
                }
                return w + 3;
            }
            case '5': {
                if (gfx) {
                    int yBot = y + (h * 42) / 100, hBot = h - (h * 42) / 100;
                    gfx->fill_round_rect(x, yBot, w, hBot, hBot / 2, fg);
                    gfx->fill_round_rect(x + t, yBot + t, w - 2*t, hBot - 2*t, (hBot - 2*t)/2, bg);
                    gfx->fill_rect(x, yBot, w/2, hBot - t, bg);
                    gfx->fill_rect(x, y, w - 2, t, fg);
                    gfx->fill_rect(x, y, t, (h * 48) / 100, fg);
                }
                return w + 3;
            }
            case '6': {
                if (gfx) {
                    gfx->fill_round_rect(x, y, w, h, w / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, h - 2*t, (w - 2*t)/2, bg);
                    gfx->fill_rect(x + t, y + t, w, h/2 - t, bg);
                    int hBot = (h * 58) / 100, yBot = y + h - hBot;
                    gfx->fill_round_rect(x, yBot, w, hBot, hBot / 2, fg);
                    gfx->fill_round_rect(x + t, yBot + t, w - 2*t, hBot - 2*t, (hBot - 2*t)/2, bg);
                }
                return w + 3;
            }
            case '7':
                if (gfx) {
                    gfx->fill_rect(x, y, w, t, fg);
                    fill_thick_line(*gfx, x + w - 2, y + t/2, x + w/4, y + h, t, fg);
                }
                return w + 3;
            case '8': {
                if (gfx) {
                    int hHalf = (h + t) / 2, yBot = y + h - hHalf;
                    gfx->fill_round_rect(x, y, w, hHalf, hHalf / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, hHalf - 2*t, (hHalf - 2*t)/2, bg);
                    gfx->fill_round_rect(x, yBot, w, hHalf, hHalf / 2, fg);
                    gfx->fill_round_rect(x + t, yBot + t, w - 2*t, hHalf - 2*t, (hHalf - 2*t)/2, bg);
                }
                return w + 3;
            }
            case '9': {
                if (gfx) {
                    gfx->fill_round_rect(x, y, w, h, w / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, h - 2*t, (w - 2*t)/2, bg);
                    gfx->fill_rect(x, y + h/2, w - t, h/2 - t, bg);
                    int hTop = (h * 58) / 100;
                    gfx->fill_round_rect(x, y, w, hTop, hTop / 2, fg);
                    gfx->fill_round_rect(x + t, y + t, w - 2*t, hTop - 2*t, (hTop - 2*t)/2, bg);
                }
                return w + 3;
            }
            default: {
                char s[2] = {ch, '\0'};
                if (!gfx) {
                    return G::text_width(s, 4);
                }
                // font 4 fallback, keeping the caller's text colour and datum
                const uint16_t old_fg = gfx->text_color(), old_bg = gfx->text_bg_color();
                const G::datum_t old_datum = gfx->text_datum();
                gfx->set_text_color(fg, bg);
                gfx->set_text_datum(G::TL_DATUM);
                const int adv = gfx->draw_char(ch, x, y, 4);
                gfx->set_text_color(old_fg, old_bg);
                gfx->set_text_datum(old_datum);
                return adv;
            }
        }
    }

    int draw_poppins_text(G *gfx, const char *str, int x, int y, int h, int t, uint16_t fg, uint16_t bg)
    {
        int curX = x;
        for (const char *p = str; *p; p++) {
            curX += draw_poppins_char(gfx, *p, curX, y, h, t, fg, bg);
        }
        return curX;
    }


    // ---------------------------------------------------------------- drawing pane placeholder

    // No per-order drawing yet: a document icon, "check the printed drawing" and the drawing number (pane must be white)
    void draw_drawing_placeholder(G &gfx, const scan_preview_t &o, int x, int y, int w, int h)
    {
        constexpr int F = G::UI_FONT;
        const uint16_t grey = G::color565(150, 150, 150);
        const int cx = x + w / 2;
        const int top = y + (h - 126) / 2;   // icon 50, gap 10, three 22 px lines
        char value[64], shown[64];

        // document icon with a folded corner
        const int ix = cx - 19;
        gfx.draw_fast_vline(ix, top, 50, grey);
        gfx.draw_fast_hline(ix, top + 49, 38, grey);
        gfx.draw_fast_vline(ix + 37, top + 10, 40, grey);
        gfx.draw_fast_hline(ix, top, 28, grey);
        gfx.draw_line(ix + 27, top, ix + 37, top + 10, grey);
        for (int i = 0; i < 3; i++) {
            gfx.draw_fast_hline(ix + 8, top + 20 + i * 8, 22, grey);
        }

        gfx.set_text_datum(G::MC_DATUM);
        gfx.set_text_color(G::color565(64, 64, 64), C_WHITE);
        gfx.draw_string("図面プレビューなし", cx, top + 71, F);
        gfx.draw_string("印刷図面で確認", cx, top + 93, F);

        dwg_text(o, value, sizeof(value));
        fit(value, F, w - 12, shown, sizeof(shown));
        gfx.set_text_color(C_CORAL, C_WHITE);
        gfx.draw_string(shown, cx, top + 115, F);
    }

    // The order's drawing fitted and centred in the pane (never enlarged), or the placeholder without one
    void draw_drawing_pane(G &gfx, const scan_preview_t &o, const drawing_t *d, int x, int y, int w, int h)
    {
        if (!d || !d->valid || strcmp(d->uid, o.uid) != 0) {
            draw_drawing_placeholder(gfx, o, x, y, w, h);
            return;
        }
        int dw = d->w, dh = d->h;
        if (dw > w || dh > h) {
            if (d->w * h > d->h * w) {   // width is the tighter side
                dw = w;
                dh = std::max(1, d->h * w / d->w);
            } else {
                dh = h;
                dw = std::max(1, d->w * h / d->h);
            }
        }
        gfx.canvas().draw_bitmap_1bpp(x + (w - dw) / 2, y + (h - dh) / 2, dw, dh,
                                      d->bits, d->w, d->h, d->stride(), C_BLACK, C_WHITE);
    }


    // Speech bubble on the idle screen: press the green button, then tap a card
    void draw_scan_hint(G &gfx)
    {
        constexpr int bx = 60, by = 120, bw = 360, bh = 110;   // bubble
        constexpr int tail_x = 240, tail_y = 252;              // tip of the tail under it

        // black outline (bubble + tail), then the light inside over it
        gfx.fill_round_rect(bx, by, bw, bh, 12, C_BLACK);
        gfx.fill_triangle(tail_x - 18, by + bh - 2, tail_x + 18, by + bh - 2, tail_x, tail_y, C_BLACK);
        gfx.fill_round_rect(bx + 2, by + 2, bw - 4, bh - 4, 10, C_PANEL_BG);
        gfx.fill_triangle(tail_x - 15, by + bh - 4, tail_x + 15, by + bh - 4, tail_x, tail_y - 4, C_PANEL_BG);

        // the green button, drawn as an icon
        gfx.fill_circle(bx + 40, by + bh / 2, 24, C_BLACK);
        gfx.fill_circle(bx + 40, by + bh / 2, 21, C_GREEN);

        const int tx = bx + 76;
        gfx.set_text_datum(G::TL_DATUM);
        gfx.set_text_color(C_TEXT, C_PANEL_BG);
        gfx.draw_string("緑のボタンを押して", tx, by + 14, 4);
        gfx.draw_string("スキャン開始", tx, by + 44, 4);
        gfx.set_text_color(G::color565(64,64,64), C_PANEL_BG);
        gfx.draw_string("その後カードをかざしてください", tx, by + 80, 2);
    }
}


// ==================================================================== UI rendering

void SCANNER_GUI::draw_header(G &gfx)
{
    gfx.fill_rect(0, 0, 480, 48, C_HEADER);

    // IxZOQ logo on a light panel, like the Setter's header (the sketch wrote "SCANNER UI" here)
    gfx.fill_rect(0, 0, LOGO_W, 48, C_HEADER_L);
    draw_logo(gfx.canvas());

    gfx.set_text_color(C_TEXT, C_HEADER);
    gfx.set_text_datum(G::MR_DATUM);
    gfx.draw_string(clock_, 410, 24, 4);   // the sketch shows a fixed "16:20"

    // Battery icon
    gfx.draw_rect(420, 15, 40, 18, C_TEXT);
    gfx.fill_rect(422, 17, 8, 14, C_GREEN);
    gfx.fill_rect(431, 17, 8, 14, C_GREEN);
    gfx.fill_rect(440, 17, 8, 14, C_GREEN);
    gfx.fill_rect(449, 17, 8, 14, C_GREEN);
    gfx.fill_rect(460, 20, 3, 8, C_TEXT);
}


void SCANNER_GUI::draw_normal_modal(G &gfx, const scan_preview_t &ord)
{
    // all text in the 18 px UI font (15% bigger); the drawing pane is narrower so the text column fits
    constexpr int F = G::UI_FONT;
    const int mx = 6, my = 54, mw = 468, mh = 260;
    char text[96], value[64];

    // Modal Base
    gfx.fill_round_rect(mx, my, mw, mh, 10, C_BLACK);
    gfx.fill_round_rect(mx + 2, my + 2, mw - 4, mh - 4, 8, C_PANEL_BG);

    // Split Line
    const int midX = mx + 200;
    gfx.draw_fast_vline(midX, my, mh, C_BLACK);
    gfx.draw_fast_vline(midX+1, my, mh, C_BLACK); // 2px border

    // --- LEFT PANE: Blueprint ---
    const int lw = midX - mx - 2;
    const uint16_t strip = G::color565(245, 245, 245);
    gfx.fill_rect(mx + 2, my + 2, lw, mh - 4, C_WHITE);

    // Top Strip: drawing number (the sketch's "SCALE 1:1 MM" dropped to give it the room)
    gfx.fill_rect(mx + 2, my + 2, lw, 24, strip);
    gfx.draw_fast_hline(mx + 2, my + 26, lw, C_GREY);
    gfx.set_text_color(G::color565(38,38,38));
    gfx.set_text_datum(G::ML_DATUM);
    dwg_text(ord, value, sizeof(value));
    snprintf(text, sizeof(text), "図番: %s", value);
    fit(text, F, lw - 12, value, sizeof(value));
    gfx.draw_string(value, mx + 8, my + 14, F);

    // Drawing area: the order's drawing, or the placeholder
    const int sy = my + mh - 50;   // bottom strips: quantity, then material
    draw_drawing_pane(gfx, ord, drawing_, mx + 2, my + 27, lw, sy - (my + 27));

    // Bottom Strips (no tolerance on the server: the quantity goes in ord.tol's place)
    gfx.fill_rect(mx + 2, sy, lw, 48, strip);
    gfx.draw_fast_hline(mx + 2, sy, lw, C_GREY);
    gfx.draw_fast_hline(mx + 2, sy + 24, lw, C_GREY);
    gfx.set_text_color(G::color565(38,38,38));
    gfx.set_text_datum(G::ML_DATUM);
    snprintf(text, sizeof(text), "数量: %d個", ord.quantity);
    gfx.draw_string(text, mx + 8, sy + 13, F);
    snprintf(text, sizeof(text), "材質: %s", or_dash(ord.material));
    fit(text, F, lw - 12, value, sizeof(value));
    gfx.draw_string(value, mx + 8, sy + 37, F);


    // --- RIGHT PANE: Telemetry ---
    const int px = midX + 10;
    const int rw = mx + mw - 10 - px;   // column width
    int py = my + 8;
    const uint16_t label_c = G::color565(115,115,115);

    // LINE POS pill grows only if the step count needs more room than "3/6"
    char pos[16];
    snprintf(pos, sizeof(pos), "%d/%d", ord.step, ord.steps);
    const int pill_w = std::max(44, G::text_width(pos, F) + 12);
    const int pill_x = px + rw - pill_w;

    // Row 1: Order ID & Line Pos
    gfx.set_text_color(C_TEXT, C_PANEL_BG);
    gfx.set_text_datum(G::TL_DATUM);
    gfx.draw_string("品目:", px, py, F);

    // item code in Poppins, 30 px tall (15% over the sketch's 26), smaller only if it would run into the pill
    int ph = 30;
    auto stroke = [](int h) { return std::max(2, (h * 4 + 13) / 26); };
    while (ph > 16 && draw_poppins_text(nullptr, ord.item, 0, 0, ph, stroke(ph), 0, 0) > pill_x - 6 - px) {
        ph--;
    }
    draw_poppins_text(&gfx, ord.item, px, py + 22, ph, stroke(ph), C_CORAL, C_PANEL_BG);

    gfx.set_text_datum(G::TR_DATUM);
    gfx.draw_string("進捗", px + rw, py, F);
    gfx.fill_round_rect(pill_x, py + 22, pill_w, 24, 4, C_BLACK);
    gfx.set_text_color(C_HEADER, C_BLACK);
    gfx.set_text_datum(G::MC_DATUM);
    gfx.draw_string(pos, pill_x + (pill_w + 1) / 2, py + 34, F);

    gfx.draw_fast_hline(px, py + 56, rw, C_GREY);

    // Line Progress Bar: segments share the box width (the sketch's 32 px ones overflowed it at 6 steps)
    py += 62;
    int barW = std::max(3, (rw + 4) / std::max(ord.steps, 1) - 4);
    for(int i=1; i<=ord.steps; i++) {
        uint16_t bColor = (i < ord.step) ? C_GREEN : (i == ord.step ? C_CORAL : C_GREY);
        uint16_t outline = (i <= ord.step) ? C_BLACK : G::color565(160,160,160);
        gfx.fill_round_rect(px + (i-1)*(barW+4), py, barW, 6, 2, bColor);
        gfx.draw_round_rect(px + (i-1)*(barW+4), py, barW, 6, 2, outline);
    }

    // Rows 2-4 are 42 px boxes: an 18 px label, then an 18 px value
    auto box = [&](int y, uint16_t fill, uint16_t border) {
        gfx.fill_round_rect(px, y, rw, 42, 4, fill);
        gfx.draw_round_rect(px, y, rw, 42, 4, border);
    };
    const int half = rw / 2;

    // Row 2: Part Name
    py += 10;
    box(py, C_WHITE, C_GREY);
    gfx.set_text_color(label_c, C_WHITE);
    gfx.set_text_datum(G::TL_DATUM);
    gfx.draw_string("品名", px + 6, py + 3, F);
    gfx.set_text_color(C_TEXT, C_WHITE);
    fit(or_dash(ord.part), F, rw - 12, value, sizeof(value));
    gfx.draw_string(value, px + 6, py + 22, F);

    // Row 3: Confirm Station (the step a YES records)
    py += 46;
    const uint16_t mustard = G::color565(247, 235, 206);
    box(py, mustard, C_HEADER);
    gfx.set_text_color(G::color565(64,64,64), mustard);
    gfx.draw_string("記録する工程", px + 6, py + 3, F);
    event_text(ord, value, sizeof(value));
    gfx.set_text_color(C_TEXT, mustard);
    if (value[0]) {   // 開始 / 完了 etc., ending left of the green dot
        gfx.set_text_datum(G::TR_DATUM);
        gfx.draw_string(value, px + rw - 20, py + 3, F);
        gfx.set_text_datum(G::TL_DATUM);
    }
    station_text(ord, rw - 12, value, sizeof(value));
    gfx.draw_string(value, px + 6, py + 22, F);
    gfx.fill_circle(px + rw - 11, py + 12, 4, C_GREEN);

    // Row 4: Dates (start = order registered, end = due date)
    py += 46;
    box(py, C_WHITE, C_GREY);
    gfx.set_text_color(C_TEXT, C_WHITE);
    gfx.draw_string("受注日:", px + 6, py + 3, F);
    gfx.set_text_color(C_CORAL, C_WHITE);
    mmdd(ord.ordered, value, sizeof(value));
    gfx.draw_string(value, px + 6, py + 22, F);

    gfx.draw_fast_vline(px + half - 4, py + 4, 34, C_GREY);

    gfx.set_text_color(C_TEXT, C_WHITE);
    gfx.draw_string("納期:", px + half + 4, py + 3, F);
    gfx.set_text_color(C_CORAL, C_WHITE);
    mmdd(ord.due, value, sizeof(value));
    gfx.draw_string(value, px + half + 4, py + 22, F);

    // Row 5: Cust / Order no. (no engineer on the server: the customer's order number takes its place)
    py += 46;
    gfx.set_text_color(label_c, C_PANEL_BG);
    gfx.draw_string("得意先:", px, py, F);
    gfx.set_text_color(C_TEXT, C_PANEL_BG);
    fit(or_dash(ord.customer), F, half - 10, value, sizeof(value));
    gfx.draw_string(value, px, py + 19, F);

    gfx.draw_fast_vline(px + half - 4, py, 37, C_GREY);

    gfx.set_text_color(label_c, C_PANEL_BG);
    gfx.draw_string("注文番号:", px + half + 4, py, F);
    gfx.set_text_color(C_TEXT, C_PANEL_BG);
    fit(or_dash(ord.order_number), F, rw - half - 4, value, sizeof(value));
    gfx.draw_string(value, px + half + 4, py + 19, F);
}


void SCANNER_GUI::draw_enhanced_modal(G &gfx, const scan_preview_t &ord)
{
    // all text in the 18 px UI font (15% bigger), like the normal view
    constexpr int F = G::UI_FONT;
    const int mx = 8, my = 52, mw = 464, mh = 262;
    const uint16_t dark = G::color565(20,20,20);
    char text[96], value[64];

    gfx.fill_round_rect(mx, my, mw, mh, 10, C_BLACK);
    gfx.fill_round_rect(mx + 2, my + 2, mw - 4, mh - 4, 8, C_WHITE);

    // Top Header
    gfx.fill_rect(mx + 2, my + 2, mw - 4, 30, dark);
    gfx.set_text_color(C_CORAL, dark);
    gfx.set_text_datum(G::ML_DATUM);
    const int id_w = gfx.draw_string(ord.item, mx + 10, my + 17, F);

    char stn[24];
    snprintf(stn, sizeof(stn), "進捗 %d/%d", ord.step, ord.steps);
    const int part_x = mx + 10 + id_w + 8;
    snprintf(text, sizeof(text), "| %s", or_dash(ord.part));
    fit(text, F, (mx + mw - 10 - G::text_width(stn, F) - 10) - part_x, value, sizeof(value));
    gfx.set_text_color(C_GREY, dark);
    gfx.draw_string(value, part_x, my + 17, F);

    gfx.set_text_datum(G::MR_DATUM);
    gfx.set_text_color(C_HEADER, dark);
    gfx.draw_string(stn, mx + mw - 10, my + 17, F);

    // Split Line (the info column is 20 px wider than the sketch's for the bigger text)
    const int rightColW = 150;
    const int midX = mx + mw - rightColW;
    gfx.draw_fast_vline(midX, my + 32, mh - 32, C_BLACK);
    gfx.draw_fast_vline(midX+1, my + 32, mh - 32, C_BLACK);

    // Large drawing area: the order's drawing at full size, or the placeholder
    draw_drawing_pane(gfx, ord, drawing_, mx + 2, my + 32, midX - mx - 2, mh - 34);

    // Right Info Column: five specs, 18 px label over 18 px value
    const int px = midX + 6;
    int py = my + 38;
    const uint16_t col_bg = G::color565(245, 245, 245);
    gfx.fill_rect(midX + 2, my + 32, rightColW - 4, mh - 34, col_bg);

    auto drawSpec = [&](int &yPos, const char *label, const char *val, bool isRed = false) {
        char shown[48];
        fit(or_dash(val), F, rightColW - 16, shown, sizeof(shown));
        gfx.set_text_color(G::color565(115,115,115), col_bg);
        gfx.set_text_datum(G::TL_DATUM);
        gfx.draw_string(label, px, yPos, F);
        gfx.set_text_color(isRed ? C_CORAL : C_TEXT, col_bg);
        gfx.draw_string(shown, px, yPos + 20, F);
        gfx.draw_fast_hline(px, yPos + 41, rightColW - 16, C_GREY);
        yPos += 44;
    };

    char dwg[48], qty[24];
    dwg_text(ord, dwg, sizeof(dwg));
    snprintf(qty, sizeof(qty), "%d個", ord.quantity);
    drawSpec(py, "図面番号", dwg);
    drawSpec(py, "材質", ord.material);
    drawSpec(py, "数量", qty, true);                  // TOLERANCE in the sketch
    drawSpec(py, "得意先", ord.customer);
    drawSpec(py, "客先注文番号", ord.order_number);   // LEAD ENGINEER in the sketch
}


void SCANNER_GUI::render_scene(G &gfx)
{
    gfx.fill_screen(C_BG);
    draw_header(gfx);

    if (has_order_) {
        if (enhanced_) {
            draw_enhanced_modal(gfx, order_);
        } else {
            draw_normal_modal(gfx, order_);
        }
    } else if (!banner_) {
        draw_scan_hint(gfx);   // idle: tell the worker how to start a scan
    }

    if (banner_) {
        gfx.fill_round_rect(70, 130, 340, 60, 12, C_BLACK);
        gfx.fill_round_rect(72, 132, 336, 56, 10, G::color565(247, 247, 247));

        gfx.set_text_color(banner_color_, G::color565(247, 247, 247));
        gfx.set_text_datum(G::MC_DATUM);
        gfx.draw_string(banner_title_, 240, 150, 4);

        gfx.set_text_color(G::color565(64,64,64), G::color565(247, 247, 247));
        gfx.draw_string(banner_subtitle_, 240, 175, 2);
    }
}


// ==================================================================== calls from the scanner task

bool SCANNER_GUI::init()
{
    return display_ && canvas_.init();
}


// Like updateDisplay(): renderScene() once per 16-row band of rows y0..y1-1
void SCANNER_GUI::redraw(int y0, int y1)
{
    canvas_.render(*display_, y0, y1, [this](CANVAS &c) {
        TFT_GFX gfx(c);
        render_scene(gfx);
    });
}


void SCANNER_GUI::show_blank()
{
    banner_ = false;
    has_order_ = false;
    enhanced_ = false;
    update_clock();
    redraw(0, CANVAS::HEIGHT);
}


void SCANNER_GUI::show_order(const scan_preview_t &order, const drawing_t *drawing)
{
    banner_ = false;
    enhanced_ = false;
    order_ = order;
    drawing_ = drawing;
    has_order_ = true;
    update_clock();
    redraw(0, CANVAS::HEIGHT);
}


void SCANNER_GUI::show_drawing(const drawing_t *drawing)
{
    drawing_ = drawing;
    if (has_order_ && !banner_) {
        redraw(HEADER_H, CANVAS::HEIGHT);   // the modal only; the header is unchanged
    }
}


void SCANNER_GUI::toggle_enhanced()
{
    if (has_order_) {
        enhanced_ = !enhanced_;
        redraw(0, CANVAS::HEIGHT);
    }
}


void SCANNER_GUI::show_banner(const char *title, const char *subtitle, banner_t color, int ms, bool keep_order)
{
    fit(title, 4, 330, banner_title_, sizeof(banner_title_));
    fit(subtitle, 2, 330, banner_subtitle_, sizeof(banner_subtitle_));
    banner_color_ = (color == banner_t::GOOD) ? C_GREEN : C_CORAL;
    banner_ = true;
    enhanced_ = false;
    has_order_ = has_order_ && keep_order;
    banner_until_ = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
    update_clock();
    redraw(0, CANVAS::HEIGHT);
}


void SCANNER_GUI::tick()
{
    // like loop(): the banner times out, then back to the blank grey screen
    if (banner_ && (int32_t)(xTaskGetTickCount() - banner_until_) >= 0) {
        show_blank();
        return;
    }
    if (update_clock()) {
        redraw(0, HEADER_H);
    }
}


// Clock text "HH:MM" from SNTP time (JST); "--:--" until the time is known. True if it changed.
bool SCANNER_GUI::update_clock()
{
    char text[8] = "--:--";
    time_t now = time(nullptr);
    if (now > 1700000000) {
        struct tm t;
        localtime_r(&now, &t);
        strftime(text, sizeof(text), "%H:%M", &t);
    }
    if (strcmp(text, clock_) == 0) {
        return false;
    }
    strlcpy(clock_, text, sizeof(clock_));
    return true;
}
