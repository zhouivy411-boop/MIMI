"""Build the small fixed Chinese UI font used by the 240x240 screen."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT=Path(__file__).resolve().parents[1]
OUT=ROOT/'firmware'/'mori_pet'/'cn_font.cpp'
CHARS='咪启动中等待配网连接手机热点打开正在络长按一下说话我听聆想陪着你再试次这里慢呼吸起休息会做得很好出去走无线已保存成功请找家长或老师和朋友聊一聊可信任大人联系守护识别准备回答音频未就绪先麦克风焦虑'
FONT=ImageFont.truetype(r'C:\Windows\Fonts\msyh.ttc',16)

def glyph(ch):
    im=Image.new('1',(16,16),0);d=ImageDraw.Draw(im)
    box=d.textbbox((0,0),ch,font=FONT)
    x=(16-(box[2]-box[0]))//2-box[0];y=(16-(box[3]-box[1]))//2-box[1]
    d.text((x,y),ch,font=FONT,fill=1)
    rows=[]
    for yy in range(16):
        v=0
        for xx in range(16):v|=(1 if im.getpixel((xx,yy)) else 0)<<(15-xx)
        rows.append(v)
    return rows

lines=['#include "cn_font.h"','',f'const CnGlyph CN_GLYPHS[{len(set(CHARS))}] PROGMEM = {{']
for ch in sorted(set(CHARS),key=ord):
    rows=','.join(f'0x{x:04X}' for x in glyph(ch))
    lines.append(f'  {{0x{ord(ch):04X},{{{rows}}}}}, // {ch}')
lines+=['};',f'const uint16_t CN_GLYPH_COUNT={len(set(CHARS))};','']
OUT.write_text('\n'.join(lines),encoding='utf-8')
print(OUT)

