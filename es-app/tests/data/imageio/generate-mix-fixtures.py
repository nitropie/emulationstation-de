import struct,zlib
from pathlib import Path
root=Path(__file__).resolve().parent
def chunk(kind,data): return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data)&0xffffffff)
def create(name,w,h,pixel):
 raw=b''.join(b'\0'+b''.join(bytes(pixel(x,y)) for x in range(w)) for y in range(h))
 png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',w,h,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b'')
 (root/name).write_bytes(png)
create('screenshot.png',320,180,lambda x,y:(220,30,20,255) if x<160 else (20,40,220,255))
for name,color,size in [('marquee.png',(250,160,20),(180,70)),('box.png',(20,200,50),(90,160)),('cover.png',(20,180,210),(90,160)),('physical.png',(180,30,200),(140,100))]:
 w,h=size
 create(name,w,h,lambda x,y,c=color,w=w,h=h:(*c,255) if 5<=x<w-5 and 5<=y<h-5 else (0,0,0,0))
