#!/usr/bin/env python3
"""Render README media by replaying vexzord.ino's LCD drawing calls.

This is NOT a hand-drawn mockup and NOT a photo. Every shape below is a
transcription of the firmware's own drawing code (same 240x135 coordinate
space, same RGB565 palette, same geometry for drawSkullJaw /
drawMascotSkullJaw / drawHeaderSkull, bootScreen phases and drawMenu),
rasterised at native resolution and upscaled x2 with nearest-neighbour.

Known approximations (everything else is 1:1 with the .ino):
  * Font glyphs: M5Unified's built-in GLCD bitmap font is not embedded;
    DejaVu Sans Mono Bold is used at the same text sizes/positions.
  * Random elements (boot glitch chars, drip lengths, blood wash) use a
    fixed seed, so they differ from any given power-on.
  * Sample state: battery 82%, dashboard SSID = SSID_NAME default,
    victim count 7, mascot hunting phrase.
  * GIF frame sampling: boot/menu delays are replayed but some phases are
    sampled (durations scaled) so the file stays a reasonable size.
Outputs: media/{menu,portal,duck,recon,dashboard,boot_anim}.svg
         + media/layout_anim.gif (boot sequence, then main menu)
"""
import math
import pathlib
import random

ROOT = pathlib.Path(__file__).resolve().parent.parent
MEDIA = ROOT / "media"
W, H = 240, 135

# --- Palette: RGB565 values exactly as #defined in vexzord.ino -------------
def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)

def expand(c):
    r, g, b = (c >> 11) & 0x1F, (c >> 5) & 0x3F, c & 0x1F
    return ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))

def hexcol(c):
    return "#%02x%02x%02x" % expand(c)

BLACK = 0x0000
WHITE = 0xFFFF
C_BG      = rgb565(14, 6, 7)
C_ACCENT  = rgb565(140, 16, 18)
C_ACCENT2 = rgb565(210, 48, 44)
C_OK      = rgb565(70, 165, 92)
C_MUTED   = rgb565(156, 128, 128)
C_COUNT   = rgb565(255, 74, 58)
C_DANGER  = rgb565(229, 72, 77)
C_BONE    = rgb565(226, 222, 220)
C_BONE_HI = rgb565(255, 255, 255)
C_BONE_SH = rgb565(158, 150, 150)
C_BONE_SH2 = rgb565(104, 96, 98)
C_SOCKET  = rgb565(8, 3, 4)
C_EYE     = rgb565(255, 36, 32)
C_EYEDIM  = rgb565(120, 14, 12)
C_BG2     = rgb565(4, 1, 2)
C_BLOOD   = rgb565(150, 10, 12)
C_BLOOD_DK = rgb565(72, 4, 6)
C_BLOOD_HI = rgb565(224, 48, 46)
C_INK     = rgb565(9, 7, 9)
C_PANEL   = rgb565(25, 18, 20)
C_PANEL2  = rgb565(38, 24, 27)
C_LINE    = rgb565(82, 52, 55)
C_BONE_DIM = rgb565(205, 197, 190)
C_ASH     = rgb565(145, 130, 130)
C_SEL     = rgb565(116, 13, 17)
C_HDR_MID = rgb565(24, 16, 18)
C_ACC_HI  = rgb565(224, 58, 54)
C_HDR_BOT = rgb565(68, 8, 10)

def blend565(fg, bg, alpha):  # blendRGB565() in the .ino
    fr, fg5, fb = (fg >> 11) & 0x1F, (fg >> 5) & 0x3F, fg & 0x1F
    br, bg6, bb = (bg >> 11) & 0x1F, (bg >> 5) & 0x3F, bg & 0x1F
    r = (fr * alpha + br * (255 - alpha)) // 255
    g = (fg5 * alpha + bg6 * (255 - alpha)) // 255
    b = (fb * alpha + bb * (255 - alpha)) // 255
    return (r << 11) | (g << 5) | b

# --- LCD backends: same primitive calls as M5.Lcd.* ------------------------
class RasterLCD:
    """240x135 PIL canvas; primitives mirror LovyanGFX semantics."""
    def __init__(self):
        from PIL import Image, ImageDraw
        self.im = Image.new("RGB", (W, H), expand(BLACK))
        self.d = ImageDraw.Draw(self.im)
        self._fonts = {}
    def _font(self, size):
        if size not in self._fonts:
            from PIL import ImageFont
            try:
                self._fonts[size] = ImageFont.truetype(
                    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 8 * size)
            except OSError:
                self._fonts[size] = ImageFont.load_default()
        return self._fonts[size]
    def fill_screen(self, c): self.d.rectangle([0, 0, W - 1, H - 1], fill=expand(c))
    def fill_rect(self, x, y, w, h, c):
        if w > 0 and h > 0: self.d.rectangle([x, y, x + w - 1, y + h - 1], fill=expand(c))
    def fill_circle(self, x, y, r, c): self.d.ellipse([x - r, y - r, x + r, y + r], fill=expand(c))
    def draw_circle(self, x, y, r, c): self.d.ellipse([x - r, y - r, x + r, y + r], outline=expand(c))
    def fill_ellipse(self, x, y, rx, ry, c):
        self.d.ellipse([x - rx, y - ry, x + rx, y + ry], fill=expand(c))
    def fill_round_rect(self, x, y, w, h, r, c):
        if w <= 0 or h <= 0: return
        self.d.rounded_rectangle([x, y, x + w - 1, y + h - 1], radius=r, fill=expand(c))
    def draw_round_rect(self, x, y, w, h, r, c):
        self.d.rounded_rectangle([x, y, x + w - 1, y + h - 1], radius=r, outline=expand(c))
    def fill_triangle(self, x0, y0, x1, y1, x2, y2, c):
        self.d.polygon([(x0, y0), (x1, y1), (x2, y2)], fill=expand(c))
    def hline(self, x, y, w, c): self.fill_rect(x, y, w, 1, c)
    def vline(self, x, y, h, c): self.fill_rect(x, y, 1, h, c)
    def pixel(self, x, y, c):
        if 0 <= x < W and 0 <= y < H: self.im.putpixel((x, y), expand(c))
    def text(self, s, x, y, size, c, datum="TL", bg=None):
        f = self._font(size)
        tw = self.d.textlength(s, font=f)
        th = 8 * size
        if datum in ("ML", "MC", "MR"): y = y - th // 2
        if datum in ("MC",): x = x - tw / 2
        if datum in ("MR",): x = x - tw
        if bg is not None: self.fill_rect(int(x), int(y), int(tw) + 1, th, bg)
        self.d.text((x, y), s, fill=expand(c), font=f)
    def snapshot(self):
        from PIL import Image
        return self.im.resize((W * 2, H * 2), Image.NEAREST)

class SvgLCD:
    """Same calls, emitted as SVG shapes (viewBox = native 240x135)."""
    def __init__(self):
        self.parts = []
    def fill_screen(self, c): self.fill_rect(0, 0, W, H, c)
    def fill_rect(self, x, y, w, h, c):
        if w > 0 and h > 0:
            self.parts.append(f"<rect x='{x}' y='{y}' width='{w}' height='{h}' fill='{hexcol(c)}'/>")
    def fill_circle(self, x, y, r, c):
        self.parts.append(f"<circle cx='{x}' cy='{y}' r='{r}' fill='{hexcol(c)}'/>")
    def draw_circle(self, x, y, r, c):
        self.parts.append(f"<circle cx='{x}' cy='{y}' r='{r}' fill='none' stroke='{hexcol(c)}'/>")
    def fill_ellipse(self, x, y, rx, ry, c):
        self.parts.append(f"<ellipse cx='{x}' cy='{y}' rx='{rx}' ry='{ry}' fill='{hexcol(c)}'/>")
    def fill_round_rect(self, x, y, w, h, r, c):
        if w <= 0 or h <= 0: return
        self.parts.append(f"<rect x='{x}' y='{y}' width='{w}' height='{h}' rx='{r}' fill='{hexcol(c)}'/>")
    def draw_round_rect(self, x, y, w, h, r, c):
        self.parts.append(f"<rect x='{x}' y='{y}' width='{w}' height='{h}' rx='{r}' fill='none' stroke='{hexcol(c)}'/>")
    def fill_triangle(self, x0, y0, x1, y1, x2, y2, c):
        self.parts.append(f"<polygon points='{x0},{y0} {x1},{y1} {x2},{y2}' fill='{hexcol(c)}'/>")
    def hline(self, x, y, w, c): self.fill_rect(x, y, w, 1, c)
    def vline(self, x, y, h, c): self.fill_rect(x, y, 1, h, c)
    def pixel(self, x, y, c): self.fill_rect(x, y, 1, 1, c)
    def text(self, s, x, y, size, c, datum="TL", bg=None):
        anchor = {"TL": "start", "ML": "start", "MC": "middle", "MR": "end"}[datum]
        base = y + (8 * size if datum == "TL" else 4 * size)
        esc = s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
        self.parts.append(
            f"<text x='{x}' y='{base}' font-size='{8 * size}' fill='{hexcol(c)}' "
            f"font-family='DejaVu Sans Mono,monospace' font-weight='bold' "
            f"text-anchor='{anchor}'>{esc}</text>")
    def svg(self):
        return ("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 240 135' "
                "width='480' height='270'>"
                "<!-- rendered by replaying vexzord.ino LCD calls; not a photo -->"
                + "".join(self.parts) + "</svg>\n")

# --- Transcribed firmware drawing code -------------------------------------
def fill_vgrad(lcd, x, y, w, h, c1, c2):  # fillVGrad()
    if h < 1: return
    r1, g1, b1 = (c1 >> 11) & 0x1F, (c1 >> 5) & 0x3F, c1 & 0x1F
    r2, g2, b2 = (c2 >> 11) & 0x1F, (c2 >> 5) & 0x3F, c2 & 0x1F
    d = (h - 1) if h > 1 else 1
    for i in range(h):
        # C integer division truncates toward zero
        r = r1 + int((r2 - r1) * i / d); g = g1 + int((g2 - g1) * i / d); b = b1 + int((b2 - b1) * i / d)
        lcd.hline(x, y + i, w, (r << 11) | (g << 5) | b)

def fill_bg_band(lcd, y, h):  # fillBgBand()
    r1, g1, b1 = (C_BG >> 11) & 0x1F, (C_BG >> 5) & 0x3F, C_BG & 0x1F
    r2, g2, b2 = (C_BG2 >> 11) & 0x1F, (C_BG2 >> 5) & 0x3F, C_BG2 & 0x1F
    for i in range(h):
        yy = y + i
        if yy < 0 or yy >= 135: continue
        r = r1 + int((r2 - r1) * yy / 134); g = g1 + int((g2 - g1) * yy / 134); b = b1 + int((b2 - b1) * yy / 134)
        lcd.hline(0, yy, 240, (r << 11) | (g << 5) | b)

def bone_blob(lcd, x, y, rx, ry):  # boneBlob()
    lcd.fill_ellipse(x + 1, y + 2, rx + 1, ry + 1, C_BONE_SH2)
    lcd.fill_ellipse(x + 2, y + 3, rx, ry, C_BONE_SH)
    lcd.fill_ellipse(x, y, rx, ry, C_BONE)
    lcd.fill_ellipse(x - rx // 3, y - ry // 3, rx // 3, ry // 4, C_BONE_HI)

LAUGH_SYL_MS, LAUGH_GAP_MS, LAUGH_NSYL = 160, 60, 7
LAUGH_TOTAL_MS = LAUGH_NSYL * (LAUGH_SYL_MS + LAUGH_GAP_MS)
def laugh_jaw_drop(el, max_drop):  # laughJawDrop()
    if el >= LAUGH_TOTAL_MS: return 0
    pos = el % (LAUGH_SYL_MS + LAUGH_GAP_MS)
    if pos >= LAUGH_SYL_MS: return 0
    k = math.sin(math.pi * pos / LAUGH_SYL_MS)
    return int(k * max_drop + 0.5)

def skull_gaze(ms, amp):  # skullGaze()
    ph = (ms // 100) % 64
    tri = ph if ph < 32 else 63 - ph
    return (tri * 2 * amp) // 31 - amp

def draw_skull_jaw(lcd, cx, cy, jaw_drop, eye_col, gaze):  # drawSkullJaw()
    jaw_drop = max(0, min(7, jaw_drop))
    is_open = jaw_drop > 0
    jt = cy + 12 + jaw_drop
    lcd.fill_circle(cx - 23, jt + 5, 7, C_BONE_SH2)
    lcd.fill_circle(cx + 23, jt + 5, 7, C_BONE_SH2)
    lcd.fill_round_rect(cx - 22, jt + 4, 44, 26, 10, C_BONE_SH2)
    lcd.fill_round_rect(cx - 23, jt + 3, 44, 26, 10, C_BONE_SH)
    lcd.fill_round_rect(cx - 23, jt + 2, 44, 25, 10, C_BONE)
    lcd.fill_ellipse(cx, jt + 23, 15, 6, C_BONE)
    lcd.fill_ellipse(cx + 8, jt + 20, 10, 5, C_BONE_SH)
    lcd.fill_ellipse(cx, jt + 22, 13, 5, C_BONE)
    lcd.fill_ellipse(cx + 2, cy + 1, 40, 35, C_BONE_SH2)
    lcd.fill_ellipse(cx + 2, cy, 39, 34, C_BONE_SH)
    lcd.fill_ellipse(cx, cy - 2, 39, 34, C_BONE)
    lcd.fill_ellipse(cx + 36, cy - 2, 4, 18, C_BONE_SH)
    lcd.fill_ellipse(cx - 37, cy - 4, 3, 14, C_BONE_DIM)
    lcd.fill_ellipse(cx, cy + 15, 29, 20, C_BONE)
    lcd.fill_ellipse(cx - 28, cy + 12, 11, 8, C_BONE)
    lcd.fill_ellipse(cx + 28, cy + 12, 11, 8, C_BONE)
    lcd.fill_ellipse(cx - 27, cy + 20, 7, 4, C_BONE_SH)
    lcd.fill_ellipse(cx + 27, cy + 20, 7, 4, C_BONE_SH)
    lcd.fill_ellipse(cx - 15, cy - 21, 10, 5, C_BONE_HI)
    lcd.fill_ellipse(cx - 12, cy - 18, 10, 5, C_BONE)
    lcd.fill_round_rect(cx - 29, cy - 15, 58, 9, 4, C_BONE_DIM)
    lcd.fill_round_rect(cx - 29, cy - 16, 58, 8, 4, C_BONE)
    ex, ey = 17, cy
    for sgn in (-1, 1):
        lcd.fill_ellipse(cx + sgn * ex, ey + 2, 13, 14, C_BONE_SH)
        lcd.fill_ellipse(cx + sgn * ex, ey, 12, 13, C_SOCKET)
        lcd.fill_triangle(cx + sgn * 29, cy - 14, cx + sgn * 5, cy - 7,
                          cx + sgn * 5, cy - 16, C_BONE)
        lcd.fill_triangle(cx + sgn * 29, cy - 14, cx + sgn * 29, cy - 6,
                          cx + sgn * 24, cy - 12, C_BONE)
        lcd.fill_ellipse(cx + sgn * ex + gaze, ey + 3, 5, 6, eye_col)
        lcd.fill_circle(cx + sgn * ex + gaze, ey + 3, 2, C_SOCKET)
        lcd.pixel(cx + sgn * ex + gaze - 2, ey, C_BONE_HI)
    lcd.fill_triangle(cx - 7, cy + 10, cx + 7, cy + 10, cx, cy + 23, C_SOCKET)
    lcd.fill_circle(cx - 4, cy + 11, 4, C_SOCKET)
    lcd.fill_circle(cx + 4, cy + 11, 4, C_SOCKET)
    for i in range(9): lcd.pixel(cx + 15 + i, cy - 29 + i // 2, C_BONE_SH2)
    for i in range(6): lcd.pixel(cx + 20 + i // 2, cy - 25 + i, C_BONE_SH2)
    for i in range(6): lcd.pixel(cx - 30 + i, cy + 6 + i // 2, C_BONE_SH2)
    for i in range(5): lcd.pixel(cx + 8 - i // 2, cy - 33 + i, C_BONE_SH2)
    uy = cy + 24
    lcd.fill_round_rect(cx - 20, uy - 1, 40, 15 + jaw_drop, 3, C_SOCKET)
    for i, h in enumerate([7, 10, 9, 8, 9, 10, 7]):
        tx = cx - 19 + i * 6
        lcd.fill_round_rect(tx, uy, 5, h, 1, C_BONE)
        if i in (1, 5):
            lcd.fill_triangle(tx, uy + h - 1, tx + 4, uy + h - 1, tx + 2, uy + h + 3, C_BONE)
    ly = uy + 12 + jaw_drop if is_open else uy + 9
    for i in range(6):
        lcd.fill_round_rect(cx - 16 + i * 6, ly, 5, 6, 1, C_BONE_DIM)
    if not is_open:
        lcd.hline(cx - 19, uy + 9, 38, C_BONE_SH2)


def draw_mascot_skull_jaw(lcd, cx, cy, jd, eye_col, blink, gaze):  # drawMascotSkullJaw()
    jd = max(0, min(3, jd))
    is_open = jd > 0
    lcd.fill_round_rect(cx - 7, cy + 4 + jd, 14, 8, 3, C_BONE_SH)
    lcd.fill_round_rect(cx - 7, cy + 3 + jd, 14, 8, 3, C_BONE)
    lcd.fill_ellipse(cx, cy + 9 + jd, 5, 2, C_BONE)
    lcd.fill_ellipse(cx + 1, cy, 12, 12, C_BONE_SH)
    lcd.fill_ellipse(cx, cy - 1, 12, 12, C_BONE)
    lcd.fill_ellipse(cx + 10, cy - 1, 2, 7, C_BONE_SH)
    lcd.fill_ellipse(cx, cy + 4, 9, 7, C_BONE)
    lcd.fill_ellipse(cx - 8, cy + 6, 3, 2, C_BONE_SH)
    lcd.fill_ellipse(cx + 8, cy + 6, 3, 2, C_BONE_SH)
    lcd.fill_ellipse(cx - 5, cy - 7, 4, 2, C_BONE_HI)
    lcd.fill_ellipse(cx - 4, cy - 6, 4, 2, C_BONE)
    ex = 5
    for sgn in (-1, 1):
        lcd.fill_ellipse(cx + sgn * ex, cy, 3, 4, C_SOCKET)
        lcd.fill_triangle(cx + sgn * 9, cy - 5, cx + sgn, cy - 2,
                          cx + sgn, cy - 6, C_BONE)
        if blink:
            lcd.hline(cx + sgn * ex - 2, cy, 5, eye_col)
        else:
            lcd.fill_circle(cx + sgn * ex + gaze, cy + 1, 2, eye_col)
            lcd.pixel(cx + sgn * ex + gaze, cy + 1, C_SOCKET)
    lcd.fill_triangle(cx - 2, cy + 3, cx + 2, cy + 3, cx, cy + 6, C_SOCKET)
    lcd.pixel(cx + 5, cy - 10, C_BONE_SH2)
    lcd.pixel(cx + 6, cy - 9, C_BONE_SH2)
    lcd.pixel(cx + 7, cy - 9, C_BONE_SH2)
    lcd.fill_round_rect(cx - 6, cy + 7, 12, 3 + jd, 1, C_SOCKET)
    for i in range(4):
        lcd.fill_rect(cx - 6 + i * 3, cy + 7, 2, 2, C_BONE)
    lcd.fill_triangle(cx - 3, cy + 8, cx - 1, cy + 8, cx - 2, cy + 10, C_BONE)
    lcd.fill_triangle(cx + 1, cy + 8, cx + 3, cy + 8, cx + 2, cy + 10, C_BONE)
    if is_open:
        for i in range(4):
            lcd.fill_rect(cx - 5 + i * 3, cy + 9 + jd, 2, 2, C_BONE_DIM)


def draw_header_skull(lcd, cx, cy):  # drawHeaderSkull()
    lcd.fill_ellipse(cx, cy - 1, 6, 6, C_BONE)
    lcd.fill_ellipse(cx + 5, cy - 1, 1, 4, C_BONE_SH)
    lcd.fill_round_rect(cx - 4, cy + 3, 8, 4, 1, C_BONE)
    lcd.fill_circle(cx - 2, cy - 1, 2, C_SOCKET)
    lcd.fill_circle(cx + 2, cy - 1, 2, C_SOCKET)
    lcd.pixel(cx - 2, cy - 1, C_EYE)
    lcd.pixel(cx + 2, cy - 1, C_EYE)
    lcd.pixel(cx, cy + 2, C_SOCKET)
    lcd.pixel(cx + 3, cy - 6, C_BONE_SH2)
    lcd.vline(cx - 2, cy + 3, 4, C_HDR_BOT)
    lcd.vline(cx, cy + 3, 4, C_HDR_BOT)
    lcd.vline(cx + 2, cy + 3, 4, C_HDR_BOT)


def draw_blood_drip(lcd, x, top, length):  # drawBloodDrip()
    if length < 1: return
    lcd.fill_rect(x - 1, top, 3, length, C_BLOOD)
    lcd.vline(x - 2, top, length, C_BLOOD_DK)
    lcd.vline(x + 1, top, length, C_BLOOD_HI)
    lcd.fill_circle(x, top + length, 2, C_BLOOD)
    lcd.pixel(x - 1, top + length - 1, C_BLOOD_HI)

def draw_blood_frame_p(lcd, p):  # drawBloodFrameP()
    p = max(0.0, min(1.0, p))
    lcd.hline(0, 26, 240, C_BLOOD_DK)
    lcd.hline(0, 27, 240, C_BLOOD)
    draw_blood_drip(lcd, 2, 28, int(66 * p))
    draw_blood_drip(lcd, 5, 28, int(30 * p))
    draw_blood_drip(lcd, 234, 28, int(42 * p))
    draw_blood_drip(lcd, 237, 28, int(88 * p))

def ui_card(lcd, x, y, w, h, sel):  # uiCard()
    lcd.fill_round_rect(x, y, w, h, 6, C_SEL if sel else C_PANEL)
    lcd.draw_round_rect(x, y, w, h, 6, C_ACC_HI if sel else C_LINE)
    if sel: lcd.hline(x + 8, y + 1, w - 16, C_BLOOD_HI)

def ui_header_bar(lcd, title, skull=True):  # uiHeaderBar()
    fill_vgrad(lcd, 0, 0, 240, 26, C_PANEL2, C_INK)
    lcd.hline(0, 26, 240, C_BLOOD)
    lcd.fill_rect(54, 27, 2, 4, C_BLOOD); lcd.fill_circle(55, 32, 2, C_BLOOD)
    lcd.fill_rect(186, 27, 2, 3, C_BLOOD); lcd.fill_circle(187, 31, 2, C_BLOOD)
    if skull: draw_header_skull(lcd, 14, 12)
    lcd.text(title, 28 if skull else 8, 13, 2, C_BONE_HI, "ML")

def draw_battery_at(lcd, bx, by, fg, bg, pct=82):  # drawBatteryAt() (pct = sample state)
    bw, bh = 26, 13
    col = C_OK if pct > 50 else (C_COUNT if pct > 20 else C_DANGER)
    lcd.fill_rect(bx - 40, by - 2, 40 + bw + 6, bh + 5, bg)
    lcd.draw_round_rect(bx, by, bw, bh, 2, fg)
    lcd.fill_rect(bx + bw, by + 4, 3, bh - 8, fg)
    lcd.fill_rect(bx + 2, by + 2, (bw - 4) * pct // 100, bh - 4, col)
    lcd.text(f"{pct}%", bx - 5, by + bh // 2, 1, fg, "MR")

IC = {n: i for i, n in enumerate(
    ["TOOLS", "CONFIG", "POWER", "PLAY", "INFO", "TRASH", "TOGGLE",
     "BRIGHT", "FLIP", "BACK", "DUCK", "TWIN", "KEY"])}
def draw_menu_icon(lcd, t, cx, cy, col, bg):  # drawMenuIcon()
    if t == IC["TOOLS"]:
        lcd.hline(cx - 6, cy - 3, 12, col); lcd.fill_rect(cx - 4, cy - 4, 3, 3, col)
        lcd.hline(cx - 6, cy + 3, 12, col); lcd.fill_rect(cx + 2, cy + 2, 3, 3, col)
    elif t == IC["CONFIG"]:
        lcd.draw_circle(cx, cy, 4, col); lcd.fill_circle(cx, cy, 1, col)
        lcd.fill_rect(cx - 1, cy - 6, 2, 2, col); lcd.fill_rect(cx - 1, cy + 4, 2, 2, col)
        lcd.fill_rect(cx - 6, cy - 1, 2, 2, col); lcd.fill_rect(cx + 4, cy - 1, 2, 2, col)
    elif t == IC["POWER"]:
        lcd.draw_circle(cx, cy + 1, 5, col)
        lcd.fill_rect(cx - 3, cy - 5, 7, 3, bg)
        lcd.vline(cx, cy - 5, 6, col)
    elif t == IC["PLAY"]:
        lcd.fill_triangle(cx - 3, cy - 5, cx - 3, cy + 5, cx + 5, cy, col)
    elif t == IC["INFO"]:
        lcd.fill_circle(cx, cy - 4, 1, col); lcd.fill_rect(cx - 1, cy - 1, 2, 6, col)
    elif t == IC["TRASH"]:
        lcd.fill_rect(cx - 4, cy - 2, 8, 7, col); lcd.fill_rect(cx - 5, cy - 4, 10, 2, col)
        lcd.fill_rect(cx - 1, cy - 6, 2, 2, col)
        lcd.vline(cx - 2, cy - 1, 5, bg); lcd.vline(cx + 1, cy - 1, 5, bg)
    elif t == IC["TOGGLE"]:
        lcd.draw_round_rect(cx - 6, cy - 3, 12, 6, 3, col); lcd.fill_circle(cx + 3, cy, 2, col)
    elif t == IC["BRIGHT"]:
        lcd.fill_circle(cx, cy, 3, col)
        lcd.vline(cx, cy - 6, 2, col); lcd.vline(cx, cy + 5, 2, col)
        lcd.hline(cx - 6, cy, 2, col); lcd.hline(cx + 5, cy, 2, col)
        lcd.fill_rect(cx - 5, cy - 5, 2, 2, col); lcd.fill_rect(cx + 4, cy - 5, 2, 2, col)
        lcd.fill_rect(cx - 5, cy + 4, 2, 2, col); lcd.fill_rect(cx + 4, cy + 4, 2, 2, col)
    elif t == IC["FLIP"]:
        lcd.draw_round_rect(cx - 5, cy - 5, 10, 10, 2, col)
        lcd.fill_triangle(cx - 5, cy - 5, cx - 1, cy - 5, cx - 5, cy - 1, col)
        lcd.fill_triangle(cx + 5, cy + 5, cx + 1, cy + 5, cx + 5, cy + 1, col)
    elif t == IC["BACK"]:
        lcd.fill_triangle(cx - 4, cy, cx + 1, cy - 5, cx + 1, cy + 5, col)
        lcd.fill_rect(cx + 1, cy - 1, 5, 2, col)
    elif t == IC["DUCK"]:
        lcd.draw_round_rect(cx - 7, cy - 4, 14, 9, 2, col)
        for dx in (-4, -1, 2, 4): lcd.pixel(cx + dx, cy - 1, col)
        lcd.hline(cx - 4, cy + 2, 8, col)
    elif t == IC["TWIN"]:
        lcd.fill_circle(cx - 3, cy + 4, 2, col)
        lcd.draw_circle(cx - 3, cy + 4, 5, col)
        lcd.draw_circle(cx - 3, cy + 4, 8, col)
        lcd.fill_rect(cx - 3, cy + 4, 12, 7, bg)
    elif t == IC["KEY"]:
        lcd.draw_circle(cx - 3, cy - 1, 3, col)
        lcd.fill_circle(cx - 3, cy - 1, 1, bg)
        lcd.hline(cx, cy - 1, 7, col)
        lcd.vline(cx + 4, cy - 1, 3, col)
        lcd.vline(cx + 6, cy - 1, 3, col)

MENUS = {
    "main":   ("MAIN MENU", 5, True,
               [("Evil Portal", "TOOLS"), ("WiFi Duck", "DUCK"), ("Recon", "TWIN"),
                ("Configuration", "CONFIG"), ("Exit", "POWER")]),
    "portal": ("EVIL PORTAL", 6, False,
               [("Start Portal", "PLAY"), ("Evil Twin", "TWIN"), ("Capture WPA", "KEY"),
                ("Device Info", "INFO"), ("Reset Captures", "TRASH"), ("Back", "BACK")]),
    "duck":   ("WIFI DUCK", 4, False,
               [("Start Duck", "PLAY"), ("BLE Duck", "PLAY"),
                ("Device Info", "INFO"), ("Back", "BACK")]),
    "recon":  ("RECON", 15, False,
               [("Probe Sniffer", "TWIN"), ("Beacon Flood", "TWIN"), ("Karma", "KEY"),
                ("BLE Scan", "TWIN"), ("BLE Spam", "TWIN")]),
}

def draw_menu_row(lcd, label, icon, slot, sel, main, xoff=0):  # drawMenuRow()
    y0, row_h, inner = (32, 24, 20) if main else (28, 20, 17)
    y = y0 + slot * row_h
    x = 8 + xoff
    yc = y + inner // 2
    if xoff: fill_bg_band(lcd, y, row_h)
    ui_card(lcd, x, y, 224, inner, sel)
    if sel: lcd.fill_triangle(x + 212, yc - 4, x + 212, yc + 4, x + 218, yc, C_BONE_HI)
    chip_r = inner // 2 - 1
    lcd.fill_circle(x + 15, yc, chip_r, C_ACCENT if sel else C_PANEL2)
    lcd.draw_circle(x + 15, yc, chip_r, C_BLOOD_HI if sel else C_LINE)
    draw_menu_icon(lcd, IC[icon], x + 15, yc,
                   C_BONE_HI if sel else C_ASH, C_ACCENT if sel else C_PANEL2)
    lcd.text(label, x + 30, yc, 2, C_BONE_HI if sel else C_BONE_DIM, "ML")

def draw_menu_footer(lcd, sel, n, main):  # drawMenuFooter()
    lcd.fill_round_rect(4, 126, 232, 9, 4, C_INK)
    lcd.text("B:move  A:select" if main else "B:move  holdB:back  A:ok", 10, 130, 1, C_ASH, "ML")
    tx, tw = 168, 38
    lcd.fill_round_rect(tx, 128, tw, 4, 2, C_PANEL2)
    fw = (tw - 2) * sel // (n - 1) if n > 1 else tw - 2
    lcd.fill_round_rect(tx + 1, 129, max(4, fw), 2, 1, C_ACCENT2)
    lcd.text(f"{sel + 1}/{n}", 230, 130, 1, C_BONE_DIM, "MR")

def draw_menu(lcd, key, sel=0):
    title, n, main, items = MENUS[key]
    fill_bg_band(lcd, 0, 135)
    ui_header_bar(lcd, title, True)
    draw_battery_at(lcd, 206, 6, C_BONE_DIM, C_HDR_MID)
    vis = 4 if main else 5
    for slot in range(min(vis, len(items))):
        label, icon = items[slot]
        draw_menu_row(lcd, label, icon, slot, slot == sel, main)
    draw_menu_footer(lcd, sel, n, main)
    draw_blood_frame_p(lcd, 1.0)

def draw_dashboard(lcd):  # drawMainScreen() + drawMascot(), sample state
    lcd.fill_screen(C_BG)
    ui_header_bar(lcd, "VEXZORD", True)
    lcd.fill_circle(228, 13, 5, C_OK)  # drawStatusDot(true)
    lcd.text("SSID", 8, 32, 1, C_MUTED, "TL")
    lcd.text("Wi-Fi Gratis", 8, 42, 2, WHITE, "TL")  # SSID_NAME default
    draw_battery_at(lcd, 208, 38, C_MUTED, C_BG)
    ui_card(lcd, 4, 59, 232, 34, False)
    lcd.text("JOIN WI-FI, THEN OPEN:", 10, 62, 1, C_ASH, "TL")
    lcd.text("Portal", 10, 73, 1, C_ASH, "TL")
    lcd.text("http://172.0.0.1/", 56, 73, 1, C_ACCENT2, "TL")
    lcd.text("Admin", 10, 83, 1, C_ASH, "TL")
    lcd.text("http://172.0.0.1/admin", 56, 83, 1, C_ACCENT2, "TL")
    ui_card(lcd, 3, 96, 234, 36, False)
    lcd.text("7", 232, 114, 4, C_COUNT, "MR")
    # drawMascot(): hunting mood, bob -1, sway/gaze 0 sample
    lcd.fill_rect(8, 99, 126, 30, C_PANEL)
    draw_mascot_skull_jaw(lcd, 26, 113, 0, C_EYE, False, 0)
    lcd.text("VICTIMS", 46, 104, 1, C_ASH, "TL")
    lcd.text("farejando...", 46, 117, 1, C_ACCENT2, "TL")
    draw_blood_frame_p(lcd, 1.0)

def draw_boot_final(lcd):
    """bootScreen() phase 3 end state, for boot_anim.svg."""
    lcd.fill_screen(BLACK)
    fill_vgrad(lcd, 0, 115, 240, 20, C_BLOOD_DK, C_BLOOD)
    draw_skull_jaw(lcd, 120, 38, 7, C_EYE, 0)
    draw_blood_drip(lcd, 103, 51, 36)
    draw_blood_drip(lcd, 137, 51, 36)
    lcd.text("HA HA HA!", 120, 101, 2, C_EYE, "MC", bg=BLACK)
    lcd.text("VEXZORD  -  loading", 120, 114, 1, C_MUTED, "MC", bg=BLACK)
    lcd.draw_round_rect(40, 124, 160, 7, 3, C_MUTED)
    lcd.fill_round_rect(43, 127, 154, 1, 2, C_ACCENT)

# --- GIF: bootScreen() replay, then drawMenu(animate) + selection moves ----
def gif_frames():
    rng = random.Random(0xE57A)  # fixed seed for glitch chars / drip lengths
    lcd = RasterLCD()
    frames, durations = [], []
    def snap(ms):
        frames.append(lcd.snapshot()); durations.append(ms)

    # Phase 0: eyes open in the dark, look around, one blink (18 x 50 ms)
    lcd.fill_screen(BLACK)
    for f in range(18):
        lcd.fill_rect(84, 44, 72, 32, BLACK)
        gaze = skull_gaze(f * 50, 3)
        ec = blend565(C_EYE, BLACK, min(255, 90 + f * 9))
        if f in (9, 10):
            lcd.hline(98, 60, 10, ec); lcd.hline(132, 60, 10, ec)
        else:
            lcd.fill_ellipse(103, 60, 7, 8, ec); lcd.fill_ellipse(137, 60, 7, 8, ec)
            lcd.fill_circle(103 + gaze, 61, 2, BLACK)
            lcd.fill_circle(137 + gaze, 61, 2, BLACK)
        snap(50)
    lcd.fill_rect(84, 44, 72, 32, BLACK)

    # Phase 1: letter-by-letter glitch reveal + scan line
    name, char_w, text_x, text_y = "VEXZORD", 24, (240 - 7 * 24) // 2, 30
    for i in range(7):
        for _ in range(2):
            fake = chr(ord('A') + rng.randrange(26))
            gx = text_x + i * char_w + rng.randrange(-3, 4)
            gy = text_y + rng.randrange(-2, 3)
            gc = blend565(C_EYE, C_BG, 80 + rng.randrange(100))
            lcd.text(fake, gx, gy, 3, gc, "TL")
            snap(35)
            lcd.fill_rect(text_x + i * char_w - 4, text_y - 3, char_w + 8, 30, BLACK)
        lcd.text(name[i], text_x + i * char_w, text_y, 3, C_EYE, "TL")
        for s in range(10):
            sy = text_y - 4 + s * 3
            lcd.hline(0, sy, 240, blend565(C_ACCENT2, BLACK, 160 - s * 15))
            if s in (3, 7): snap(30)
            lcd.hline(0, sy, 240, BLACK)
        for j in range(i + 1):
            lcd.text(name[j], text_x + j * char_w, text_y, 3, C_EYE, "TL")
        snap(60)
    for a in range(0, 256, 51):  # subtitle fade (sampled)
        lcd.text("multi-tool  //  m5stickS3", 120, 62, 1, blend565(C_MUTED, BLACK, a), "MC")
        snap(40)
    snap(300)

    # Phase 2: blood drips from each letter + pool (1500 ms, sampled)
    drip_x = [text_x + i * char_w + char_w // 2 for i in range(7)]
    drip_target = [30 + rng.randrange(40) for _ in range(7)]
    for step in range(1, 11):
        t = step / 10
        for i in range(7):
            p = max(0.0, min(1.0, (t - i * 0.08) / (1.0 - i * 0.08)))
            draw_blood_drip(lcd, drip_x[i], text_y + 22, int(p * drip_target[i]))
        pool = int(t * 20)
        if pool > 0: fill_vgrad(lcd, 0, 135 - pool, 240, pool, C_BLOOD_DK, C_BLOOD)
        snap(150)

    # Phase 3: skull rises laughing (2500 ms @55 ms, sampled every 2nd frame)
    bx, by, bw, bh, cx, cy_base, p3dur = 40, 124, 160, 7, 120, 38, 2500
    alpha, pulse_dir, el = 255, -1, 0
    while el < p3dur:
        t = el / p3dur
        jaw = laugh_jaw_drop(el, 7)
        is_open = jaw > 2
        alpha += pulse_dir * 12
        if alpha <= 40: alpha, pulse_dir = 40, 1
        if alpha >= 255: alpha, pulse_dir = 255, -1
        lcd.fill_rect(0, 0, 240, 110, BLACK)
        if alpha > 20 and t < 0.7:
            tc = blend565(C_EYE, BLACK, alpha)
            for j in range(7):
                lcd.text(name[j], text_x + j * char_w, text_y, 3, tc, "TL")
        skull_off = max(0, int((1.0 - t) * 30))
        bob = 1 if jaw > 4 else 0
        sway = skull_gaze(el, 2)
        draw_skull_jaw(lcd, cx + sway, cy_base + bob + skull_off, jaw,
                       C_EYE if is_open else C_EYEDIM, skull_gaze(el, 3))
        tear = el // 180
        if tear > 2:
            ey = cy_base + bob + skull_off + 2
            draw_blood_drip(lcd, cx + sway - 17, ey + 11, min(tear, 36))
            draw_blood_drip(lcd, cx + sway + 17, ey + 11, min(tear, 36))
        if jaw > 4 and t > 0.15:
            lcd.text("HA HA HA!", 120, 101, 2, C_EYE, "MC", bg=BLACK)
        lcd.text("VEXZORD  -  loading", 120, 114, 1, C_MUTED, "MC", bg=BLACK)
        lcd.draw_round_rect(bx, by, bw, bh, 3, C_MUTED)
        w = min(bw - 6, (bw - 6) * el // p3dur)
        lcd.fill_round_rect(bx + 3, by + 3, w, bh - 6, 2, C_ACCENT)
        if (el // 55) % 2 == 0: snap(110)
        el += 55
    lcd.fill_round_rect(bx + 3, by + 3, bw - 6, bh - 6, 2, C_ACCENT)
    snap(150)

    # bloodWash(1200): drips from top + pool (sampled)
    xs = [6 + i * (228 // 14) for i in range(15)]
    targets = [45 + rng.randrange(85) for _ in range(15)]
    for step in range(1, 9):
        t = step / 8
        for i in range(15):
            p = max(0.0, min(1.0, (t - (i % 3) * 0.10) / (1.0 - (i % 3) * 0.10)))
            draw_blood_drip(lcd, xs[i], 0, int(p * targets[i]))
        pool = int(t * 26)
        if pool > 0: fill_vgrad(lcd, 0, 135 - pool, 240, pool, C_BLOOD_DK, C_BLOOD)
        snap(150)
    snap(200)

    # Main menu: drawMenu(animate=true) entrance, then selection moves
    title, n, main, items = MENUS["main"]
    fill_bg_band(lcd, 0, 135)
    ui_header_bar(lcd, title, True)
    draw_battery_at(lcd, 206, 6, C_BONE_DIM, C_HDR_MID)
    y0, row_h, band_h = 32, 24, 4 * 24 + 4
    for f in range(1, 9):  # animateMenuIn()
        fill_bg_band(lcd, y0, band_h)
        for s in range(4):
            denom = 8 - s * 0.7
            p = (f - s * 0.7) / denom if denom > 0.5 else 1.0
            if p <= 0: continue
            p = min(1.0, p)
            e = 1 - (1 - p) ** 3
            draw_menu_row(lcd, items[s][0], items[s][1], s, s == 0, True, int((1 - e) * 230))
        snap(60)
    fill_bg_band(lcd, y0, band_h)
    for s in range(4):
        draw_menu_row(lcd, items[s][0], items[s][1], s, s == 0, True)
    draw_menu_footer(lcd, 0, n, main)
    for f in range(1, 7):  # animateBloodFrame()
        draw_blood_frame_p(lcd, f / 6)
        snap(40)
    snap(500)
    for sel in range(1, 4):  # moveSelection() down the menu
        draw_menu_row(lcd, items[sel - 1][0], items[sel - 1][1], sel - 1, False, True)
        draw_menu_row(lcd, items[sel][0], items[sel][1], sel, True, True)
        lcd.draw_round_rect(8, y0 + sel * row_h, 224, 20, 6, C_BONE_HI)  # flash
        snap(90)
        draw_menu_row(lcd, items[sel][0], items[sel][1], sel, True, True)
        draw_menu_footer(lcd, sel, n, main)
        snap(450)
    snap(700)
    return frames, durations

def main():
    MEDIA.mkdir(exist_ok=True)
    for key in ("main", "portal", "duck", "recon"):
        lcd = SvgLCD(); draw_menu(lcd, key)
        name = "menu" if key == "main" else key
        (MEDIA / f"{name}.svg").write_text(lcd.svg())
    lcd = SvgLCD(); draw_dashboard(lcd)
    (MEDIA / "dashboard.svg").write_text(lcd.svg())
    lcd = SvgLCD(); draw_boot_final(lcd)
    (MEDIA / "boot_anim.svg").write_text(lcd.svg())
    frames, durations = gif_frames()
    frames[0].save(MEDIA / "layout_anim.gif", save_all=True,
                   append_images=frames[1:], duration=durations, loop=0, optimize=True)
    print(f"media regenerated from vexzord.ino drawing calls "
          f"({len(frames)} GIF frames, {sum(durations)/1000:.1f}s)")

if __name__ == "__main__":
    main()
