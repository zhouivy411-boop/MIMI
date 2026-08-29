"""Convert the approved atlases into 160 RGB565 RLE keyframes.

This is an asset-format converter, not an animation transform: every source cell
is only uniformly downscaled. No mesh warp, squash/stretch or procedural redraw.
"""
from collections import deque
from pathlib import Path
from statistics import median
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
ACTION_SHEETS = [
    (ROOT / "art" / "calico_walk_16.png", ROOT / "art" / "calico_walk_mid_16.png", False),
    (ROOT / "art" / "calico_play_16.png", ROOT / "art" / "calico_play_mid_16.png", True),
    (ROOT / "art" / "calico_rest_16.png", ROOT / "art" / "calico_rest_mid_16.png", False),
]
BOOT_PAT_SHEET = ROOT / "art" / "calico_boot_64.png"
OUT = ROOT / "firmware" / "mori_pet" / "cat_sprites.cpp"
KEY = 0xF81F


def background_mask(im: Image.Image) -> list[bool]:
    """Flood only pale-yellow pixels connected to the cell edge.

    This keeps the white fur because the dark outline encloses it, while removing
    the generated pale backdrop and its very light vignette.
    """
    w, h = im.size
    px = im.load()
    mask = [False] * (w * h)
    q = deque()

    def is_bg(x: int, y: int) -> bool:
        r, g, b = px[x, y][:3]
        return r > 190 and g > 175 and b > 115 and r > b + 22 and g > b + 12

    for x in range(w):
        if is_bg(x, 0): q.append((x, 0))
        if is_bg(x, h - 1): q.append((x, h - 1))
    for y in range(h):
        if is_bg(0, y): q.append((0, y))
        if is_bg(w - 1, y): q.append((w - 1, y))
    while q:
        x, y = q.popleft()
        i = y * w + x
        if mask[i] or not is_bg(x, y):
            continue
        mask[i] = True
        if x: q.append((x - 1, y))
        if x + 1 < w: q.append((x + 1, y))
        if y: q.append((x, y - 1))
        if y + 1 < h: q.append((x, y + 1))
    return mask


def rgb565(p) -> int:
    r, g, b = p[:3]
    c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
    return c if c != KEY else 0xF81E


def clean_components(mask: list[bool], image: Image.Image, keep_red_prop: bool) -> tuple[float, int]:
    """Remove artwork leaking in from neighbouring atlas cells and return anchor.

    The largest component is the cat; a detached yarn ball is intentionally not
    used as an anchor. Small components next to the cat (whiskers/outline details)
    and the current cell's red yarn are retained. Components touching a distant
    cell edge are discarded; these caused the stray paws visible at screen top.
    """
    w, h = image.size
    seen = bytearray(w * h)
    components: list[list[int]] = []
    for start, is_background in enumerate(mask):
        if is_background or seen[start]:
            continue
        q = deque([start]);seen[start] = 1;component = []
        while q:
            i = q.popleft();component.append(i);x, y = i % w, i // w
            for n in ((i-1 if x else -1),(i+1 if x+1<w else -1),(i-w if y else -1),(i+w if y+1<h else -1)):
                if n >= 0 and not seen[n] and not mask[n]:seen[n] = 1;q.append(n)
        components.append(component)
    if not components:raise RuntimeError("no foreground component")
    main = max(components, key=len)
    mx = [i % w for i in main];my = [i // w for i in main]
    left,right,top,bottom=min(mx),max(mx),min(my),max(my)
    keep=set(main);px=image.load()
    for component in components:
        if component is main:continue
        xs=[i%w for i in component];ys=[i//w for i in component]
        near=(max(xs)>=left-14 and min(xs)<=right+14 and max(ys)>=top-14 and min(ys)<=bottom+14)
        # Generated 8x8 review sheet contains small frame numbers below each
        # cat.  They are close enough to pass the generic whisker test, but are
        # always detached and wholly below the cat/ledge component.
        detached_below=min(ys)>bottom+2
        touches_edge=min(xs)==0 or max(xs)==w-1 or min(ys)==0 or max(ys)==h-1
        red=sum(1 for i in component if (lambda c:c[0]>145 and c[1]<108 and c[2]<100)(px[i%w,i//w][:3]))
        if (near and not detached_below) or (keep_red_prop and not touches_edge and red>=6):keep.update(component)
    for i,is_background in enumerate(mask):
        if not is_background and i not in keep:mask[i]=True
    return (left + right) / 2.0, bottom


def encode_frame(cell: Image.Image, target: int, keep_red_prop: bool):
    # Uniform resize of the complete square cell preserves the original pose.
    cell = cell.resize((target, target), Image.Resampling.LANCZOS)
    mask = background_mask(cell)
    w, h = cell.size
    anchor = clean_components(mask, cell, keep_red_prop)
    fg = [(i % w, i // w) for i, bg in enumerate(mask) if not bg]
    if not fg:
        raise RuntimeError("empty sprite")
    x0 = max(0, min(x for x, _ in fg) - 2)
    y0 = max(0, min(y for _, y in fg) - 2)
    x1 = min(w, max(x for x, _ in fg) + 3)
    y1 = min(h, max(y for _, y in fg) + 3)
    vals = []
    pix = cell.load()
    for y in range(y0, y1):
        for x in range(x0, x1):
            vals.append(KEY if mask[y * w + x] else rgb565(pix[x, y]))
    pairs = []
    value, count = vals[0], 0
    for v in vals:
        if v == value and count < 65535:
            count += 1
        else:
            pairs.extend((count, value))
            value, count = v, 1
    pairs.extend((count, value))
    # x/y retain the position inside the uniformly scaled reference cell.
    return x0, y0, x1 - x0, y1 - y0, pairs, anchor


def main():
    frames = []
    def load_sheet(source: Path, keep_red_prop: bool, grid: int = 4):
        atlas = Image.open(source).convert("RGB")
        aw, ah = atlas.size
        sheet = []
        for row in range(grid):
            # Every sheet uses one square-cell scale; no zooming or runtime
            # deformation is introduced by the converter.
            for col in range(grid):
                x0, x1 = round(col * aw / grid), round((col + 1) * aw / grid)
                y0, y1 = round(row * ah / grid), round((row + 1) * ah / grid)
                sheet.append(encode_frame(atlas.crop((x0, y0, x1, y1)), 200, keep_red_prop))
        return sheet

    def append_aligned(sheet):
        anchor_x = median(f[5][0] for f in sheet)
        baseline = median(f[5][1] for f in sheet)
        for x, y, w, h, pairs, (cx, bottom) in sheet:
            frames.append((x + round(anchor_x-cx), y + round(baseline-bottom), w, h, pairs))

    for original_path, midpoint_path, keep_red in ACTION_SHEETS:
        original = load_sheet(original_path, keep_red)
        midpoint = load_sheet(midpoint_path, keep_red)
        interleaved = []
        for i in range(16):interleaved.extend((original[i], midpoint[i]))
        append_aligned(interleaved)
    # A dedicated coherent 8x8 sheet replaces the old 32-frame greeting.  Its
    # 64 separately drawn poses provide slower motion without lowering UI FPS.
    append_aligned(load_sheet(BOOT_PAT_SHEET, False, 8))

    # RLE words use [8-bit run length | 8-bit global palette index]. A compact
    # 128-colour RGB322 palette is visually sufficient for the warm cartoon
    # artwork and cuts the animation payload by well over half compared with
    # storing a 16-bit colour plus a 16-bit count for every run.
    def palette_index(color: int) -> int:
        if color == KEY:return 0
        r=(color>>11)&31;g=(color>>5)&63;b=color&31
        r3=(r*7+15)//31;g2=(g*3+31)//63;b2=(b*3+15)//31
        return 1+((r3<<4)|(g2<<2)|b2)

    compact=[]
    for x,y,w,h,pairs in frames:
        runs=[]
        for p in range(0,len(pairs),2):
            remaining,index=pairs[p],palette_index(pairs[p+1])
            while remaining:
                part=min(255,remaining);remaining-=part
                if runs and (runs[-1]&0xFF)==index and (runs[-1]>>8)+part<=255:
                    runs[-1]+=part<<8
                else:runs.append((part<<8)|index)
        compact.append((x,y,w,h,runs))
    frames=compact

    lines = ['#include "cat_sprites.h"', '']
    palette=[KEY]
    for code in range(128):
        r3=(code>>4)&7;g2=(code>>2)&3;b2=code&3
        r=(r3*31+3)//7;g=(g2*63+1)//3;b=(b2*31+1)//3
        palette.append((r<<11)|(g<<5)|b)
    lines += ['const uint16_t CAT_PALETTE[129] PROGMEM = {',
              ','.join(f'0x{v:04X}' for v in palette), '};', '']
    total = 0
    for i, (_, _, _, _, runs) in enumerate(frames):
        total += len(runs) * 2
        words = ",".join(f"0x{v:04X}" for v in runs)
        lines += [f"static const uint16_t frame_{i}[] PROGMEM = {{", words, "};", ""]
    lines.append("const CatSprite CAT_FRAMES[160] = {")
    for i, (x, y, w, h, runs) in enumerate(frames):
        lines.append(f"  {{{x},{y},{w},{h},frame_{i},{len(runs)}}},")
    lines += ["};", f"// RLE payload: {total} bytes", ""]
    OUT.write_text("\n".join(lines), encoding="utf-8")
    print(f"wrote {OUT} ({OUT.stat().st_size} source bytes, {total} binary bytes)")


if __name__ == "__main__":
    main()
