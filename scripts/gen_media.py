#!/usr/bin/env python3
"""Generate README screen renders from the firmware LCD layout (240x135).

These are mockup renders drawn from the same geometry/palette as
vexzord.ino (uiCard/uiHeaderBar), NOT photos of the device.
Outputs: media/{menu,portal,duck,recon,dashboard}.svg + media/layout_anim.gif
"""
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
MEDIA = ROOT / "media"

# Palette mirrors the C_* tokens in vexzord.ino
INK, PANEL, PANEL2, LINE = "#090709", "#191214", "#26181b", "#523437"
BONE, BONE_DIM, ASH = "#ffffff", "#cdc5be", "#918282"
SEL, ACCENT, ACCENT2, BLOOD = "#740d11", "#8c1012", "#d2302c", "#960a0c"
OK = "#46a55c"
FONT = "font-family='DejaVu Sans Mono,monospace' font-weight='bold'"


def skull(cx, cy, r=6):
    return (f"<circle cx='{cx}' cy='{cy-1}' r='{r}' fill='#e2dedc'/>"
            f"<rect x='{cx-4}' y='{cy+3}' width='8' height='4' rx='1' fill='#e2dedc'/>"
            f"<circle cx='{cx-2}' cy='{cy-1}' r='2' fill='#080304'/>"
            f"<circle cx='{cx+2}' cy='{cy-1}' r='2' fill='#080304'/>"
            f"<circle cx='{cx-2}' cy='{cy-1}' r='1' fill='#ff2420'/>"
            f"<circle cx='{cx+2}' cy='{cy-1}' r='1' fill='#ff2420'/>")


def header(title):
    return f"""<defs><linearGradient id='hdr' x1='0' y1='0' x2='0' y2='1'>
<stop offset='0%' stop-color='{PANEL2}'/><stop offset='100%' stop-color='{INK}'/></linearGradient>
<linearGradient id='bg' x1='0' y1='0' x2='0' y2='1'>
<stop offset='0%' stop-color='#0e0607'/><stop offset='100%' stop-color='#040102'/></linearGradient></defs>
<rect width='240' height='135' fill='url(#bg)'/>
<rect width='240' height='26' fill='url(#hdr)'/>
<rect y='26' width='240' height='1' fill='{BLOOD}'/>
<rect x='54' y='27' width='2' height='4' fill='{BLOOD}'/><circle cx='55' cy='32' r='2' fill='{BLOOD}'/>
<rect x='186' y='27' width='2' height='3' fill='{BLOOD}'/><circle cx='187' cy='31' r='2' fill='{BLOOD}'/>
{skull(14, 12)}
<text x='28' y='18' font-size='13' fill='{BONE}' {FONT}>{title}</text>
<text x='201' y='16' font-size='7' fill='{BONE_DIM}' text-anchor='end' {FONT}>82%</text>
<rect x='206' y='6' width='26' height='13' rx='2' fill='none' stroke='{BONE_DIM}'/>
<rect x='208' y='8' width='18' height='9' fill='{OK}'/>"""


def row(y, inner, label, sel):
    yc = y + inner / 2
    body, fg = (SEL, BONE) if sel else (PANEL, BONE_DIM)
    chip, chip_line = (ACCENT, "#e0302e") if sel else (PANEL2, LINE)
    chev = f"<polygon points='220,{yc-4} 220,{yc+4} 226,{yc}' fill='{BONE}'/>" if sel else ""
    top = f"<rect x='16' y='{y+1}' width='208' height='1' fill='#e0302e'/>" if sel else ""
    return f"""<rect x='8' y='{y}' width='224' height='{inner}' rx='6' fill='{body}' stroke='{'#e03a36' if sel else LINE}'/>
{top}<circle cx='23' cy='{yc}' r='{inner/2-1}' fill='{chip}' stroke='{chip_line}'/>
<circle cx='23' cy='{yc}' r='2' fill='{'#ffffff' if sel else ASH}'/>
<text x='38' y='{yc+4}' font-size='12' fill='{fg}' {FONT}>{label}</text>{chev}"""


def footer(hint, pos, total):
    fw = max(4, 36 * (pos - 1) / max(1, total - 1)) if total > 1 else 36
    return f"""<rect x='4' y='126' width='232' height='9' rx='4' fill='{INK}'/>
<text x='10' y='133' font-size='7' fill='{ASH}' {FONT}>{hint}</text>
<rect x='168' y='128' width='38' height='4' rx='2' fill='{PANEL2}'/>
<rect x='169' y='129' width='{fw}' height='2' rx='1' fill='{ACCENT2}'/>
<text x='230' y='133' font-size='7' fill='{BONE_DIM}' text-anchor='end' {FONT}>{pos}/{total}</text>"""


def menu_svg(title, items, total, main=False):
    y0, row_h, inner = (32, 24, 20) if main else (28, 20, 17)
    rows = "".join(row(y0 + i * row_h, inner, label, i == 0) for i, label in enumerate(items))
    hint = "B:move  A:select" if main else "B:move  holdB:back  A:ok"
    return (f"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 240 135' width='480' height='270'>"
            f"<!-- render/mockup of the firmware layout, not a photo -->"
            f"{header(title)}{rows}{footer(hint, 1, total)}</svg>\n")


def dashboard_svg():
    return f"""<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 240 135' width='480' height='270'>
<!-- render/mockup of the firmware layout, not a photo -->
{header('VEXZORD')}
<circle cx='228' cy='13' r='5' fill='{OK}'/>
<text x='8' y='39' font-size='7' fill='{ASH}' {FONT}>SSID</text>
<text x='8' y='55' font-size='13' fill='{BONE}' {FONT}>FreeWiFi</text>
<rect x='4' y='59' width='232' height='34' rx='6' fill='{PANEL}' stroke='{LINE}'/>
<text x='10' y='69' font-size='7' fill='{ASH}' {FONT}>JOIN WI-FI, THEN OPEN:</text>
<text x='10' y='80' font-size='7' fill='{ASH}' {FONT}>Portal</text>
<text x='56' y='80' font-size='7' fill='{ACCENT2}' {FONT}>http://172.0.0.1/</text>
<text x='10' y='90' font-size='7' fill='{ASH}' {FONT}>Admin</text>
<text x='56' y='90' font-size='7' fill='{ACCENT2}' {FONT}>http://172.0.0.1/admin</text>
<rect x='3' y='96' width='234' height='36' rx='6' fill='{PANEL}' stroke='{LINE}'/>
{skull(26, 114, 11)}
<text x='46' y='111' font-size='7' fill='{ASH}' {FONT}>VICTIMS</text>
<text x='46' y='124' font-size='7' fill='{ACCENT2}' {FONT}>sinto cheiro de almas</text>
<text x='232' y='126' font-size='26' fill='#ff4a3a' text-anchor='end' {FONT}>7</text>
</svg>
"""


def gif():
    from PIL import Image, ImageDraw, ImageFont
    sc = 2
    items = ["Evil Portal", "WiFi Duck", "Recon", "Configuration"]
    try:
        big = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 13 * sc)
        small = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 7 * sc)
    except OSError:
        big = small = ImageFont.load_default()
    frames = []
    for step in range(16):
        sel = (step // 4) % 4
        im = Image.new("RGB", (240 * sc, 135 * sc), (14, 6, 7))
        d = ImageDraw.Draw(im)
        for i in range(26):
            c = tuple(int(a + (b - a) * i / 25) for a, b in zip((38, 24, 27), (9, 7, 9)))
            d.line([0, i * sc, 240 * sc, i * sc], fill=c, width=sc)
        d.line([0, 26 * sc, 240 * sc, 26 * sc], fill=(150, 10, 12), width=sc)
        d.ellipse([8 * sc, 5 * sc, 20 * sc, 17 * sc], fill=(226, 222, 220))
        glow = 200 + (step % 4) * 18
        for ex in (11, 16):
            d.ellipse([ex * sc, 9 * sc, (ex + 3) * sc, 12 * sc], fill=(glow, 36, 32))
        d.text((28 * sc, 13 * sc), "MAIN MENU", fill=(255, 255, 255), font=big, anchor="lm")
        d.text((201 * sc, 13 * sc), "82%", fill=(205, 197, 190), font=small, anchor="rm")
        d.rounded_rectangle([206 * sc, 6 * sc, 232 * sc, 19 * sc], 2 * sc, outline=(205, 197, 190))
        d.rectangle([208 * sc, 8 * sc, 226 * sc, 17 * sc], fill=(70, 165, 92))
        for i, label in enumerate(items):
            y, s = 32 + i * 24, i == sel
            d.rounded_rectangle([8 * sc, y * sc, 232 * sc, (y + 20) * sc], 6 * sc,
                                fill=(116, 13, 17) if s else (25, 18, 20),
                                outline=(224, 58, 54) if s else (82, 52, 55))
            yc = y + 10
            d.ellipse([14 * sc, (yc - 9) * sc, 32 * sc, (yc + 9) * sc],
                      fill=(140, 16, 18) if s else (38, 24, 27),
                      outline=(224, 48, 46) if s else (82, 52, 55))
            d.text((38 * sc, yc * sc), label, fill=(255, 255, 255) if s else (205, 197, 190),
                   font=big, anchor="lm")
            if s:
                d.polygon([(220 * sc, (yc - 4) * sc), (220 * sc, (yc + 4) * sc), (226 * sc, yc * sc)],
                          fill=(255, 255, 255))
        d.rounded_rectangle([4 * sc, 126 * sc, 236 * sc, 135 * sc], 4 * sc, fill=(9, 7, 9))
        d.text((10 * sc, 130 * sc), "B:move  A:select", fill=(145, 130, 130), font=small, anchor="lm")
        d.rounded_rectangle([168 * sc, 128 * sc, 206 * sc, 132 * sc], 2 * sc, fill=(38, 24, 27))
        fw = max(4, 36 * sel / 4)
        d.rounded_rectangle([169 * sc, 129 * sc, (169 + fw) * sc, 131 * sc], sc, fill=(210, 48, 44))
        d.text((230 * sc, 130 * sc), f"{sel + 1}/5", fill=(205, 197, 190), font=small, anchor="rm")
        frames.append(im)
    frames[0].save(MEDIA / "layout_anim.gif", save_all=True, append_images=frames[1:],
                   duration=220, loop=0, optimize=True)


def main():
    MEDIA.mkdir(exist_ok=True)
    (MEDIA / "menu.svg").write_text(menu_svg(
        "MAIN MENU", ["Evil Portal", "WiFi Duck", "Recon", "Configuration"], 5, main=True))
    (MEDIA / "portal.svg").write_text(menu_svg(
        "EVIL PORTAL", ["Start Portal", "Evil Twin", "Capture WPA", "Device Info", "Reset Captures"], 6))
    (MEDIA / "duck.svg").write_text(menu_svg(
        "WIFI DUCK", ["Start Duck", "BLE Duck", "Device Info", "Back"], 4))
    (MEDIA / "recon.svg").write_text(menu_svg(
        "RECON", ["Probe Sniffer", "Beacon Flood", "Karma", "BLE Scan", "BLE Spam"], 15))
    (MEDIA / "dashboard.svg").write_text(dashboard_svg())
    gif()
    print("media regenerated (renders/mockups, not photos)")


if __name__ == "__main__":
    main()
