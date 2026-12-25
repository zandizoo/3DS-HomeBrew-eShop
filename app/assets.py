import struct, wave, zlib
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
# icon and banner: a white download arrow on a violet-to-teal tile
def save(name, w, h):
    def px(x, y):
        # coordinates on a 48 x 48 design, centred
        k = 48 / (h * (1 if w == h else 0.8))
        u, v = (x - w / 2) * k + 24, (y - h / 2) * k + 24
        def tile(u, v):
            dx, dy = max(abs(u - 24) - 14, 0), max(abs(v - 24) - 14, 0)
            return dx * dx + dy * dy <= 64
        arrow = (20 <= u < 28 and 10 <= v < 25) or (24 <= v < 34 and abs(u - 24) < 34 - v) or (13 <= u < 35 and 36 <= v < 40)
        if tile(u, v):
            if arrow: return (255, 255, 255)
            t = min(max((u + v - 4) / 88, 0), 1)
            return tuple(int(a + (b - a) * t) for a, b in zip((124, 108, 240), (45, 212, 191)))
        return (8, 9, 14) if tile(u - 2, v - 2) else (18, 20, 29)
    raw = b"".join(b"\0" + b"".join(bytes(px(x, y)) + b"\xff" for x in range(w)) for y in range(h))
    open(name, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))
save("icon.png", 48, 48)
save("banner.png", 256, 128)
with wave.open("silent.wav", "wb") as w:
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(44100); w.writeframes(bytes(44100))
