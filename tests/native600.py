"""Check AirPrint defaults and compare emitted 600x600 and native 1200x600 dots."""
import pathlib
import struct
import subprocess

from bad import request

HD_CLIP_X = 192
HD_CLIP_Y = 192
HD_WIDTH = 9536
HD_HEIGHT = 6824
HD_BPL = HD_WIDTH // 8

def run(*args, **kwargs):
    return subprocess.check_output(args, **kwargs)

def zjs_headers(data):
    pos = data.index(b'JZJZ') + 4
    pos += struct.unpack_from('>I', data, pos)[0]  # START_DOC
    size, kind, count = struct.unpack_from('>III', data, pos)
    assert kind == 2
    items = dict(struct.unpack_from('>HxxI', data, pos + 20 + i * 12) for i in range(count))
    pos += size
    bsize, bkind = struct.unpack_from('>II', data, pos)
    assert bkind == 4 and bsize == 36
    bih = struct.unpack('>BBBBIIIBBBB', data[pos + 16:pos + 36])
    return items, bih

for path in ('/ipp/print', '/ipp/hd'):
    url = f'ipp://127.0.0.1:18632{path}'
    attrs = run('ipptool', '-tv', url, '/usr/share/cups/ipptool/get-printer-attributes.test')
    for expected in (
        f'printer-uri-supported (uri) = {url}'.encode(),
        b'printer-resolution-supported (resolution) = 1200dpi',
        b'W8,RS1200,DM1,IS1,OB9',
        b'printer-resolution-default (resolution) = 1200dpi',
        b'pwg-raster-document-resolution-supported (resolution) = 1200dpi',
        b'media-left-margin-supported (integer) = 407',
    ):
        assert expected in attrs, (path, expected)

# Use the existing full-resolution encoder directly, bypassing raster decoding.
reference = []
for page in range(2):
    dots = bytearray(620 * 7016)
    for i in range(61):
        x = 83 + i
        dots[620 * (101 + 100 * page + i) + x // 8] = 128 >> (x % 8)
    reference.append(run('tests/large', input=dots))

job = 10  # 10 pages from tests/run.sh before this test
for apple, kind in [('1', 'sgray_8'), ('0', 'sgray_8'), ('0', 'black_1'), ('0', 'srgb_8')]:
    fmt = b'image/urf' if apple == '1' else b'image/pwg-raster'
    data = run('tests/make', apple, kind, '600')
    if apple == '1':
        assert struct.unpack_from('>I', data, 32)[0] == 600
        request(fmt, data[:32] + struct.pack('>I', 1200) + data[36:], 0x411)
        request(fmt, data[:24] + struct.pack('>I', 4965) + data[28:], 0x411)
        request(fmt, data[:44] + bytes([0, 129]), 0x411)
    else:
        request(fmt, data[:284] + struct.pack('>I', 300) + data[288:], 0x411)
    request(fmt, data, 0)
    for expected in reference:
        job += 1
        assert pathlib.Path(f'tests/job-{job}.zjs').read_bytes() == expected, (fmt, kind, job)
    print('Matched native 600 dpi single-dot diagonals:', fmt, kind)

# Exercise 128-pixel literal runs, all four dither phases, white padding,
# and clipping at the opposite extreme of the allowed A4 geometry.
matrix = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))
for width, height in [(4958, 7012), (4964, 7018)]:
    header = bytearray(32)
    header[0] = 8
    struct.pack_into('>III', header, 12, width, height, 600)
    payload = bytearray(b'UNIRAST\0\0\0\0\1') + header
    payload += bytes([7, 129]) + bytes(range(128)) + bytes([128])
    for y in range(8, height, 256):
        payload += bytes([min(height-y, 256)-1, 128])
    request(b'image/urf', payload, 0)
    dots = bytearray(620 * 7016)
    for y in range(8):
        for x in range(128):
            if x < 16 * matrix[y % 4][x % 4] + 8:
                dots[620*y + x//8] |= 128 >> (x % 8)
    job += 1
    assert pathlib.Path(f'tests/job-{job}.zjs').read_bytes() == run('tests/large', input=dots)
print('Matched 600 dpi A4 rounding, grayscale thresholds and repeated rows')

# Native 1200x600 dpi output from 1200 dpi URF / PWG inputs (clipped to HP 1020 A4 printable area).
ref1200 = []
ref1200_bits = []
for page in range(2):
    dots = bytearray(HD_BPL * HD_HEIGHT)
    for i in range(61):
        oy = (101 + 100 * page + i) - HD_CLIP_Y // 2
        if 0 <= oy < HD_HEIGHT:
            for dx in (0, 1):
                sx = (83 + i) * 2 + dx
                ox = sx - HD_CLIP_X
                if 0 <= ox < HD_WIDTH:
                    dots[HD_BPL * oy + ox // 8] |= 128 >> (ox % 8)
    ref1200_bits.append(bytes(dots))
    ref1200.append(run('tests/large', '1200', input=dots))

foo2zjs = pathlib.Path.home() / 'Library/Application Support/PrintBridgeHD/foo2zjs'
for apple, kind in [('1', 'sgray_8'), ('0', 'sgray_8'), ('0', 'black_1'), ('0', 'srgb_8')]:
    fmt = b'image/urf' if apple == '1' else b'image/pwg-raster'
    data = run('tests/make', apple, kind, '1200')
    request(fmt, data, 0)
    for idx, expected in enumerate(ref1200):
        job += 1
        actual = pathlib.Path(f'tests/job-{job}.zjs').read_bytes()
        assert actual == expected, (fmt, kind, job)
        items, bih = zjs_headers(actual)
        assert [items[k] for k in (8, 9, 12, 13, 16, 17, 18, 23)] == [600, 600, HD_WIDTH, HD_HEIGHT, 2, HD_WIDTH // 2, HD_HEIGHT, 0]
        assert bih[4:7] == (9600, HD_HEIGHT, 128) and bih[9:11] == (3, 0x5c)
        if idx == 0 and apple == '1' and foo2zjs.exists():
            pbm = f'P4\n{HD_WIDTH} {HD_HEIGHT}\n'.encode() + ref1200_bits[0]
            foo_out = run(str(foo2zjs), '-z1', '-P', '-L0', '-p9', '-m1', '-s7', '-d1', '-n1', '-T3',
                          '-r1200x600', f'-g{HD_WIDTH}x{HD_HEIGHT}', input=pbm)
            assert actual[actual.index(b'JZJZ'):] == foo_out[foo_out.index(b'JZJZ'):]
    print('Matched native 1200x600 diagonals & ZjStream headers:', fmt, kind)

# Exercise iPhone & extreme A4 geometries, clipping at top/bottom/left/right margins,
# odd runs crossing HD_CLIP_Y and BOT_1200, grayscale dithering, and truncated URF rejection.
def reduce_v(top, bot, below):
    if top == bot:
        return top
    if top < 48 and bot >= 235:
        return top
    if top >= 235 and bot < 48:
        return bot if below >= 235 else top
    return (top + bot + 1) >> 1

def check_hd_clip(width, height):
    header = bytearray(32)
    header[0] = 8
    struct.pack_into('>III', header, 12, width, height, 1200)
    payload = bytearray(b'UNIRAST\0\0\0\0\1') + header
    rows = {}
    y = 0
    # Encode non-white pixels across the left margin and active area (x = 0..383 -> active ox = 0..191).
    def add(count, pixels):
        nonlocal y
        assert len(pixels) == 384
        payload.append(count - 1)
        for off in range(0, 384, 128):
            payload.append(129)
            payload.extend(pixels[off:off + 128])
        payload.append(128)
        for i in range(count):
            rows[y + i] = pixels
        y += count
    # Fill top margin and cross HD_CLIP_Y (192) on an odd boundary.
    add(190, bytes(384))
    for i, count in enumerate([1, 2, 1, 3, 6, 1, 4, 17, 2, 256, 3]):
        add(count, bytes((x * 41 + i * 73) % 256 for x in range(384)))
    bot_clip = HD_CLIP_Y + 2 * HD_HEIGHT
    while y < bot_clip - 2:
        count = min(bot_clip - 2 - y, 256)
        payload.extend([count - 1, 128])
        y += count
    # Exercise a mismatched last active pair (13838=white, 13839=black) whose lookahead
    # row 13840 is black (in bottom margin): must keep top=white, proving real lookahead at BOT_1200.
    add(1, bytes([255]) * 384)
    add(1, bytes([0]) * 384)
    add(1, bytes([0]) * 384)
    while y < height:
        count = min(height - y, 256)
        payload.extend([count - 1, 128])
        y += count
    request(b'image/urf', payload[:-1], 0x411)
    request(b'image/urf', payload, 0)
    dots = bytearray(HD_BPL * HD_HEIGHT)
    white = bytes([255]) * 384
    active_ys = sorted({(k - HD_CLIP_Y) // 2 for k in rows if HD_CLIP_Y <= k < bot_clip})
    for oy in active_ys:
        sy = HD_CLIP_Y + 2 * oy
        a = rows.get(sy, white)
        b = rows.get(sy + 1, white)
        nxt = rows.get(sy + 2, white)
        for ox in range(192):
            v = reduce_v(a[HD_CLIP_X + ox], b[HD_CLIP_X + ox], nxt[HD_CLIP_X + ox])
            if v < 16 * matrix[oy % 4][ox % 4] + 8:
                dots[HD_BPL * oy + ox // 8] |= 128 >> (ox % 8)
    return run('tests/large', '1200', input=dots)

for width, height in [(9921, 14031), (9916, 14024), (9928, 14036)]:
    expected = check_hd_clip(width, height)
    job += 1
    assert pathlib.Path(f'tests/job-{job}.zjs').read_bytes() == expected, (width, height)
print('Matched 1200x600 A4 clipping, odd boundaries, lookahead and grayscale dithering')

# Explicit 1200x600 dot maps independent of the firmware's reduction logic.
# Re-encode paired rows both ways to verify packet-boundary invariance.
def stroke_job(lines, combine):
    header = bytearray(32)
    header[0] = 8
    struct.pack_into('>III', header, 12, 9921, 14031, 1200)
    payload = bytearray(b'UNIRAST\0\0\0\0\1') + header
    payload.extend([HD_CLIP_Y - 1, 128])
    dots = bytearray(HD_BPL * HD_HEIGHT)
    for oy, (a, b, ink) in enumerate(lines):
        groups = [(1, a)] if combine and a == b else [(0, a), (0, b)]
        for rep, row in groups:
            payload.append(rep)
            payload.extend([127, 255, 63, 255])
            payload.append(129)
            payload.extend(0 if i in row else 255 for i in range(128))
            payload.append(128)
        for ox in ink:
            dots[HD_BPL * oy + ox // 8] |= 128 >> (ox % 8)
    y = HD_CLIP_Y + 2 * len(lines)
    while y < 14031:
        count = min(256, 14031 - y)
        payload.extend([count - 1, 128])
        y += count
    request(b'image/urf', payload, 0)
    return run('tests/large', '1200', input=dots)

lines = []
for oy in range(40):
    # iPhone-style repeated rows map 1:1 to native 1200x600 without horizontal loss or shaving.
    row = {0, 1, 5, 10 + oy, 119 - oy, 60, 62, 127}
    lines.append((row, row, row))
lines.append((set(), set(), set()))
for oy in range(40):
    # True 1200x1200 1-pixel 45-degree diagonals (both slopes, both phases) -> unbroken 1200x600.
    lines.append(({10 + 2 * oy}, {11 + 2 * oy}, {10 + 2 * oy, 11 + 2 * oy}))
    lines.append((set(), set(), set()))
    lines.append(({116 - 2 * oy}, {115 - 2 * oy}, {115 - 2 * oy, 116 - 2 * oy}))
    lines.append((set(), set(), set()))
# Isolated 1-source-row horizontal hairlines on even and odd vertical phases both survive unbroken.
bar = set(range(8, 120))
lines.extend([
    (bar, set(), bar),
    (set(), set(), set()),
    (set(), bar, bar),
    (set(), set(), set()),
])
# A 2-source-row horizontal stroke starting on an odd row stays 1 output row (not fattened to 2).
lines.extend([
    (set(), bar, set()),
    (bar, set(), bar),
    (set(), set(), set()),
])
# A 2-source-row (1/600") horizontal white counter straddling pair boundaries stays open.
lines.extend([
    (bar, bar, bar),
    (bar, set(), bar),
    (set(), bar, set()),
    (bar, bar, bar),
    (set(), set(), set()),
])
for combine in [True, False]:
    expected = stroke_job(lines, combine)
    job += 1
    assert pathlib.Path(f'tests/job-{job}.zjs').read_bytes() == expected, (combine, job)
print('Matched native 1200x600 lossless stems, counters, diagonals, hairlines and split runs')

# Direct asymmetric 1200x600 PWG Raster input (zero vertical reduction):
# matches ref1200 byte-for-byte, handles top/bottom boundary clipping, and rejects invalid dpi pairs.
for kind in ('sgray_8', 'black_1', 'srgb_8'):
    data = run('tests/make', '0', kind, '1200', '600')
    if kind == 'sgray_8':
        # Reject unsupported asymmetric pairs (1200x300, 600x1200) and mismatched height (14031 for 600 ydpi).
        request(b'image/pwg-raster', data[:284] + struct.pack('>I', 300) + data[288:], 0x411)
        request(b'image/pwg-raster', data[:280] + struct.pack('>II', 600, 1200) + data[288:], 0x411)
        request(b'image/pwg-raster', data[:380] + struct.pack('>I', 14031) + data[384:], 0x411)
    request(b'image/pwg-raster', data, 0)
    for expected in ref1200:
        job += 1
        assert pathlib.Path(f'tests/job-{job}.zjs').read_bytes() == expected, ('1200x600', kind, job)
print('Matched direct asymmetric 1200x600 PWG Raster (sgray_8, black_1, srgb_8)')

# Exercise asymmetric 1200x600 PWG A4 rounding extremes, repeated runs crossing top/bottom clip,
# and grayscale dithering across [HD_CLIP_X, HD_CLIP_X + HD_WIDTH).
def check_pwg_1200x600(width, height):
    header = bytearray(1796)
    struct.pack_into('>II', header, 276, 1200, 600)
    struct.pack_into('>II', header, 372, width, height)
    struct.pack_into('>IIIII', header, 384, 8, 8, width, 0, 18)
    payload = bytearray(b'RaS2') + header
    top_clip = HD_CLIP_Y // 2
    bot_clip = top_clip + HD_HEIGHT
    rows = {}
    y = 0
    def add_pwg(count, pixels):
        nonlocal y
        assert len(pixels) == 384
        payload.append(count - 1)
        for off in range(0, 384, 128):
            payload.append(129)
            payload.extend(pixels[off:off + 128])
        payload.append(128)
        for i in range(count):
            rows[y + i] = pixels
        y += count
    # Cross top_clip (96) with a repeated row, then varied grayscale patterns.
    add_pwg(94, bytes(384))
    add_pwg(5, bytes((x * 29 + 17) % 256 for x in range(384)))
    add_pwg(1, bytes((x * 53 + 91) % 256 for x in range(384)))
    add_pwg(7, bytes((x * 13 + 7) % 256 for x in range(384)))
    while y < bot_clip - 2:
        count = min(bot_clip - 2 - y, 256)
        payload.extend([count - 1, 128])
        y += count
    # Cross bot_clip (6920) with a repeated row into the bottom margin.
    add_pwg(5, bytes((x * 37 + 5) % 256 for x in range(384)))
    while y < height:
        count = min(height - y, 256)
        payload.extend([count - 1, 128])
        y += count
    request(b'image/pwg-raster', payload, 0)
    dots = bytearray(HD_BPL * HD_HEIGHT)
    for sy, row in rows.items():
        if top_clip <= sy < bot_clip:
            oy = sy - top_clip
            for ox in range(192):
                if row[HD_CLIP_X + ox] < 16 * matrix[oy % 4][ox % 4] + 8:
                    dots[HD_BPL * oy + ox // 8] |= 128 >> (ox % 8)
    return run('tests/large', '1200', input=dots)

for width, height in [(9916, 7012), (9921, 7015), (9928, 7018)]:
    expected = check_pwg_1200x600(width, height)
    job += 1
    assert pathlib.Path(f'tests/job-{job}.zjs').read_bytes() == expected, (width, height)
print('Matched asymmetric 1200x600 PWG A4 clipping, repeated boundaries and dithering')

# Verify TCP 9100 raw ZjStream pass-through (127.0.0.1:19100 on host):
# 0-byte port probe, non-printer garbage rejection, fragmented header + multi-chunk streaming.
import socket
for p in pathlib.Path('tests').glob('raw-*.zjs'):
    p.unlink()

def send_raw(chunks):
    with socket.create_connection(('127.0.0.1', 19100), timeout=5) as s:
        for ch in chunks:
            s.sendall(ch)
        s.shutdown(socket.SHUT_WR)
        while s.recv(64):
            pass

# 1. 0-byte probe (Windows Standard TCP/IP Port discovery) and non-printer garbage must not emit files.
send_raw([])
send_raw([b'GET / HTTP/1.1\r\nHost: localhost\r\n\r\n'])
assert not list(pathlib.Path('tests').glob('raw-*.zjs'))

# 2. Multi-chunk PJL+ZjStream with 1-byte fragmented prefix (> 40 KiB, crossing multiple 16 KiB buffers).
pjl_payload = ref1200[0] + (b'\x00' * 40000)
send_raw([pjl_payload[i:i + 1] for i in range(6)] + [pjl_payload[6:20000], pjl_payload[20000:]])
raw1 = pathlib.Path('tests/raw-1.zjs')
assert raw1.read_bytes() == pjl_payload

# 3. Raw JZJZ stream without PJL wrapper (> 20 KiB).
zjs_only = ref1200[0][ref1200[0].index(b'JZJZ'):] + (b'\xaa' * 25000)
send_raw([zjs_only[:2], zjs_only[2:17000], zjs_only[17000:]])
raw2 = pathlib.Path('tests/raw-2.zjs')
assert raw2.read_bytes() == zjs_only

raw1.unlink()
raw2.unlink()
print('Matched TCP 9100 raw ZjStream streaming, 0-byte probe and garbage rejection')
