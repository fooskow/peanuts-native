# A UbiArt Framework IPK archive (Ubisoft Montpellier: Rayman Legends Definitive Edition's bundle_nn.ipk): its compiled effects (.fxb) read for GLSLC outputs.
# A reader of shader_split.py: shader_readers.py has the contract and the order
#
# The layout, big-endian (version 7, the Switch's): magic 0x50EC12BA, version, platform, the data's base offset, then at +0x34 the entry count and the entries: number of
# offsets, size, compressed size (0: stored), an 8-byte time stamp, that many 8-byte offsets from the base, the folder and the file name (each a 32-bit length and its bytes),
# a checksum and a flag word. A compressed entry is one zlib stream.
# Only the .fxb entries are read: the engine compiles every effect of the game into them (enginedata/shaders/compiled/nx/*.fx.fxb: afterfx, font, movie, renderpct, 5,893
# GLSLC outputs; shaders_dev/ holds a second build of the same four), and the other 26,870 entries of bundle_nn.ipk (2.5 GB of textures, sounds, scenes) hold none: reading
# only these keeps the phone's split to the 14 MB they take in the archive.
import struct, zlib

MAGICS = ((0, b'\x50\xec\x12\xba'),)
JOB = None
VERSIONS = (7,)   # the entry layout above is checked on version 7 only
SHADERS = ('.fxb',)


def entries(f, rel):
    """[(folder + name, size, compressed size, absolute offset)] of an IPK archive open as f, or None for a version this reader does not know"""
    magic, ver, _, base = struct.unpack('>4I', f.read(16))
    if magic != 0x50EC12BA or ver not in VERSIONS:
        print(f'[RED] /{rel}: IPK version {ver}, not one this reader knows ({VERSIONS}); its shaders are left out', flush=True)
        return None
    f.seek(0x34); n, = struct.unpack('>I', f.read(4))
    out = []
    for _ in range(n):
        no, size, csize = struct.unpack('>3I', f.read(12)); f.read(8)
        offs = struct.unpack(f'>{no}Q', f.read(8 * no))
        names = []
        for _ in range(2):
            ln, = struct.unpack('>I', f.read(4)); names.append(f.read(ln).decode('utf-8', 'replace'))
        f.read(8)
        if no: out.append((names[0] + names[1], size, csize, base + offs[0]))
    return out


def scan(ss, path, rel, head, args, found, trees):
    f = ss.open(path, 'rb')
    try:
        for name, size, csize, off in entries(f, rel) or ():
            if not name.lower().endswith(SHADERS): continue
            f.seek(off); d = f.read(csize or size)
            try: d = zlib.decompress(d) if csize else d
            except zlib.error as e:
                print(f'[RED] /{rel}/{name}: the entry does not inflate ({e}); its shaders are left out', flush=True); continue
            if len(d) != size: print(f'[RED] /{rel}/{name}: {len(d)} bytes, the index says {size}', flush=True)
            ss.glslc_shaders(d, f'/{rel}/{name}', need=False, sink=found)
    finally: f.close()
    return rel, ss.uniq_keys(found), ss.var_pairs(found), trees
