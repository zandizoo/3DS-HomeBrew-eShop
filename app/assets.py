import struct, wave, zlib
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
# plain purple 256x128 banner with a white download arrow
def px(x, y):
    arrow = (112 <= x < 144 and 24 <= y < 68) or (68 <= y < 100 and abs(x - 128) < 100 - y) or (80 <= x < 176 and 106 <= y < 114)
    return b"\xff\xff\xff\xff" if arrow else b"\x53\x4a\xc8\xff"
raw = b"".join(b"\0" + b"".join(px(x, y) for x in range(256)) for y in range(128))
open("banner.png", "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 256, 128, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
with wave.open("silent.wav", "wb") as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(44100); w.writeframes(bytes(44100))
