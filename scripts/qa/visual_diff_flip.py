#!/usr/bin/env python3
"""Perceptual visual diff (NVIDIA FLIP + SSIM + 3-panel heatmap) for OpenXRay.

Runs on Python 3.9+ stdlib (no third-party packages required) and automatically
upgrades to ``flip_evaluator`` + ``Pillow`` + ``numpy`` when installed.

Exit codes:
    0  all matched scenes passed (mean_flip <= max_flip)
    1  at least one scene failed (mean_flip > max_flip or decode/size error)
    2  invalid CLI arguments, missing directories, or zero matched scenes
"""

import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from typing import Dict, List, Optional, Sequence, Tuple

IMAGE_EXTS = (".png", ".bmp", ".ppm", ".jpg", ".jpeg")
DEFAULT_MAX_FLIP = 0.15
DEFAULT_MIN_SSIM = 0.85

try:
    from PIL import Image as _PILImage  # type: ignore
except ImportError:
    _PILImage = None

try:
    import numpy as _np  # type: ignore
except ImportError:
    _np = None

try:
    import flip_evaluator as _flip  # type: ignore
except ImportError:
    _flip = None

_FALLBACK_WARNED = False


def _warn_fallback_once() -> None:
    global _FALLBACK_WARNED
    if not _FALLBACK_WARNED:
        sys.stderr.write(
            "xr-dev: visual_diff_flip: flip_evaluator unavailable; "
            "using perceptual_lab_delta_fallback\n"
        )
        sys.stderr.flush()
        _FALLBACK_WARNED = True


# ---------------------------------------------------------------------------
# Pure-Python image codecs (BMP, PPM, PNG) + external sips/ffmpeg/magick bridge
# ---------------------------------------------------------------------------


def _decode_bmp_bytes(data: bytes) -> Tuple[int, int, bytearray]:
    if len(data) < 54 or data[:2] != b"BM":
        raise ValueError("not a BMP file")
    off = struct.unpack_from("<I", data, 10)[0]
    dib_size = struct.unpack_from("<I", data, 14)[0]
    if dib_size < 40 or len(data) < 14 + dib_size:
        raise ValueError("unsupported BMP DIB header")
    w, h = struct.unpack_from("<ii", data, 18)
    planes, bpp, compression = struct.unpack_from("<HHI", data, 26)
    if planes != 1 or bpp not in (24, 32) or compression not in (0, 3) or w <= 0 or h == 0:
        raise ValueError(
            "unsupported BMP format (%dx%d %dbpp comp=%d)" % (w, h, bpp, compression)
        )
    top_down = h < 0
    h = abs(h)
    px_bytes = bpp // 8
    stride = ((bpp * w + 31) // 32) * 4
    needed = off + h * stride
    if len(data) < needed:
        raise ValueError("truncated BMP pixel data")
    out = bytearray(w * h * 3)
    row_bytes = w * px_bytes
    for y in range(h):
        sy = y if top_down else (h - 1 - y)
        src_start = off + sy * stride
        dst_start = y * w * 3
        row = data[src_start : src_start + row_bytes]
        if px_bytes == 3:
            out[dst_start : dst_start + w * 3 : 3] = row[2::3]
            out[dst_start + 1 : dst_start + w * 3 : 3] = row[1::3]
            out[dst_start + 2 : dst_start + w * 3 : 3] = row[0::3]
        else:
            out[dst_start : dst_start + w * 3 : 3] = row[2::4]
            out[dst_start + 1 : dst_start + w * 3 : 3] = row[1::4]
            out[dst_start + 2 : dst_start + w * 3 : 3] = row[0::4]
    return w, h, out


def _decode_ppm_bytes(data: bytes) -> Tuple[int, int, bytearray]:
    n = len(data)
    idx = 0

    def next_token() -> bytes:
        nonlocal idx
        while idx < n:
            b = data[idx]
            if b in (9, 10, 13, 32):
                idx += 1
            elif b == 35:  # '#'
                while idx < n and data[idx] not in (10, 13):
                    idx += 1
            else:
                break
        if idx >= n:
            raise ValueError("unexpected EOF in PPM header")
        start = idx
        while idx < n and data[idx] not in (9, 10, 13, 32, 35):
            idx += 1
        return data[start:idx]

    magic = next_token()
    if magic not in (b"P6", b"P3"):
        raise ValueError("unsupported PPM magic %r" % magic)
    w = int(next_token())
    h = int(next_token())
    maxval = int(next_token())
    if w <= 0 or h <= 0 or maxval <= 0 or maxval > 65535:
        raise ValueError("invalid PPM dimensions/maxval")

    if magic == b"P6":
        if idx < n and data[idx] in (9, 10, 13, 32):
            idx += 1
        bps = 1 if maxval < 256 else 2
        expected = w * h * 3 * bps
        if len(data) - idx < expected:
            raise ValueError("truncated P6 PPM data")
        raw = data[idx : idx + expected]
        if bps == 1 and maxval == 255:
            return w, h, bytearray(raw)
        out = bytearray(w * h * 3)
        if bps == 1:
            for i, v in enumerate(raw):
                out[i] = (v * 255 + maxval // 2) // maxval
        else:
            for i in range(w * h * 3):
                v = (raw[2 * i] << 8) | raw[2 * i + 1]
                out[i] = (v * 255 + maxval // 2) // maxval
        return w, h, out

    out = bytearray(w * h * 3)
    for i in range(w * h * 3):
        v = int(next_token())
        if maxval != 255:
            v = (v * 255 + maxval // 2) // maxval
        out[i] = max(0, min(255, v))
    return w, h, out


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _decode_png_bytes(data: bytes) -> Tuple[int, int, bytearray]:
    if len(data) < 8 or data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")
    pos = 8
    w = h = bit_depth = color_type = interlace = -1
    palette = b""
    idat_parts: List[bytes] = []

    while pos + 8 <= len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        ctype = data[pos + 4 : pos + 8]
        chunk_start = pos + 8
        chunk_end = chunk_start + length
        if chunk_end + 4 > len(data):
            raise ValueError("truncated PNG chunk")
        chunk = data[chunk_start:chunk_end]
        pos = chunk_end + 4
        if ctype == b"IHDR":
            if length != 13:
                raise ValueError("invalid IHDR length")
            w, h, bit_depth, color_type, comp, filt, interlace = struct.unpack(
                ">IIBBBBB", chunk
            )
            if comp != 0 or filt != 0:
                raise ValueError("unsupported PNG compression/filter")
        elif ctype == b"PLTE":
            palette = chunk
        elif ctype == b"IDAT":
            idat_parts.append(chunk)
        elif ctype == b"IEND":
            break

    if w <= 0 or h <= 0 or bit_depth != 8 or interlace != 0:
        raise ValueError(
            "unsupported PNG (%dx%d depth=%d interlace=%d)"
            % (w, h, bit_depth, interlace)
        )
    channels_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in channels_map:
        raise ValueError("unsupported PNG color_type=%d" % color_type)
    if color_type == 3 and not palette:
        raise ValueError("indexed PNG missing PLTE")
    bpp = channels_map[color_type]
    raw = zlib.decompress(b"".join(idat_parts))
    stride = w * bpp
    if len(raw) < h * (stride + 1):
        raise ValueError("truncated PNG scanlines")

    prev = bytearray(stride)
    recon = bytearray(h * stride)
    for y in range(h):
        row_in_off = y * (stride + 1)
        ftype = raw[row_in_off]
        row = bytearray(raw[row_in_off + 1 : row_in_off + 1 + stride])
        if ftype == 0:
            pass
        elif ftype == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + _paeth(a, b, c)) & 0xFF
        else:
            raise ValueError("unknown PNG filter type %d" % ftype)
        recon[y * stride : (y + 1) * stride] = row
        prev = row

    if color_type == 2:
        return w, h, recon
    out = bytearray(w * h * 3)
    if color_type == 6:
        out[0::3] = recon[0::4]
        out[1::3] = recon[1::4]
        out[2::3] = recon[2::4]
    elif color_type == 0:
        out[0::3] = recon
        out[1::3] = recon
        out[2::3] = recon
    elif color_type == 4:
        gray = recon[0::2]
        out[0::3] = gray
        out[1::3] = gray
        out[2::3] = gray
    elif color_type == 3:
        plen = len(palette) // 3
        for i, idx in enumerate(recon):
            if idx >= plen:
                raise ValueError("PNG palette index out of range")
            p = idx * 3
            d = i * 3
            out[d : d + 3] = palette[p : p + 3]
    return w, h, out


def _convert_via_external_tool(path: str, tmpdir: str) -> Tuple[int, int, bytearray]:
    sips = "/usr/bin/sips" if os.path.isfile("/usr/bin/sips") else shutil.which("sips")
    if sips:
        out_bmp = os.path.join(tmpdir, "decoded.bmp")
        subprocess.run(
            [sips, "-s", "format", "bmp", path, "--out", out_bmp],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
            timeout=60,
        )
        with open(out_bmp, "rb") as fh:
            return _decode_bmp_bytes(fh.read())

    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg:
        out_ppm = os.path.join(tmpdir, "decoded.ppm")
        subprocess.run(
            [ffmpeg, "-y", "-loglevel", "error", "-i", path, "-f", "image2", "-vcodec", "ppm", out_ppm],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
            timeout=60,
        )
        with open(out_ppm, "rb") as fh:
            return _decode_ppm_bytes(fh.read())

    for magick_bin in ("magick", "convert"):
        tool = shutil.which(magick_bin)
        if tool:
            out_ppm = os.path.join(tmpdir, "decoded.ppm")
            subprocess.run(
                [tool, path, out_ppm],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=True,
                timeout=60,
            )
            with open(out_ppm, "rb") as fh:
                return _decode_ppm_bytes(fh.read())

    djpeg = shutil.which("djpeg")
    if djpeg:
        out_ppm = os.path.join(tmpdir, "decoded.ppm")
        subprocess.run(
            [djpeg, "-ppm", "-outfile", out_ppm, path],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
            timeout=60,
        )
        with open(out_ppm, "rb") as fh:
            return _decode_ppm_bytes(fh.read())

    gdk_res = _decode_gdk_pixbuf(path)
    if gdk_res is not None:
        return gdk_res

    raise RuntimeError(
        "cannot decode %s without Pillow, sips, ffmpeg, ImageMagick, djpeg, or gdk-pixbuf" % path
    )


def _decode_gdk_pixbuf(path: str) -> Optional[Tuple[int, int, bytearray]]:
    try:
        import ctypes

        pb = ctypes.CDLL("libgdk_pixbuf-2.0.so.0")
        go = ctypes.CDLL("libgobject-2.0.so.0")
    except OSError:
        return None
    pb.gdk_pixbuf_new_from_file.argtypes = [ctypes.c_char_p, ctypes.c_void_p]
    pb.gdk_pixbuf_new_from_file.restype = ctypes.c_void_p
    pb.gdk_pixbuf_get_width.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_width.restype = ctypes.c_int
    pb.gdk_pixbuf_get_height.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_height.restype = ctypes.c_int
    pb.gdk_pixbuf_get_rowstride.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_rowstride.restype = ctypes.c_int
    pb.gdk_pixbuf_get_n_channels.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_n_channels.restype = ctypes.c_int
    pb.gdk_pixbuf_get_pixels.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_pixels.restype = ctypes.c_void_p
    go.g_object_unref.argtypes = [ctypes.c_void_p]
    pix = pb.gdk_pixbuf_new_from_file(os.fsencode(path), None)
    if not pix:
        return None
    try:
        w = pb.gdk_pixbuf_get_width(pix)
        h = pb.gdk_pixbuf_get_height(pix)
        rs = pb.gdk_pixbuf_get_rowstride(pix)
        ch = pb.gdk_pixbuf_get_n_channels(pix)
        ptr = pb.gdk_pixbuf_get_pixels(pix)
        if w <= 0 or h <= 0 or ch not in (3, 4) or rs < w * ch or not ptr:
            return None
        raw = ctypes.string_at(ptr, rs * (h - 1) + w * ch)
    finally:
        go.g_object_unref(pix)
    if ch == 3 and rs == w * 3:
        return w, h, bytearray(raw)
    out = bytearray(w * h * 3)
    for y in range(h):
        row = raw[y * rs : y * rs + w * ch]
        dst = y * w * 3
        if ch == 3:
            out[dst : dst + w * 3] = row
        else:
            out[dst : dst + w * 3 : 3] = row[0::4]
            out[dst + 1 : dst + w * 3 : 3] = row[1::4]
            out[dst + 2 : dst + w * 3 : 3] = row[2::4]
    return w, h, out


def decode_image(path: str) -> Tuple[int, int, bytearray]:
    if _PILImage is not None:
        with _PILImage.open(path) as img:
            rgb = img.convert("RGB")
            return rgb.width, rgb.height, bytearray(rgb.tobytes())

    with open(path, "rb") as fh:
        header = fh.read(16)
        fh.seek(0)
        if header[:2] == b"BM":
            return _decode_bmp_bytes(fh.read())
        if header[:2] in (b"P6", b"P3"):
            return _decode_ppm_bytes(fh.read())
        if header[:8] == b"\x89PNG\r\n\x1a\n":
            return _decode_png_bytes(fh.read())

    with tempfile.TemporaryDirectory(prefix="xr-flip-") as tmpdir:
        return _convert_via_external_tool(path, tmpdir)


def _png_chunk(ctype: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(ctype + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + ctype + data + struct.pack(">I", crc)


def write_png_rgb(path: str, width: int, height: int, rgb: bytes) -> None:
    if _PILImage is not None:
        img = _PILImage.frombytes("RGB", (width, height), bytes(rgb))
        img.save(path, format="PNG")
        return

    stride = width * 3
    raw = bytearray(height * (stride + 1))
    for y in range(height):
        src = y * stride
        dst = y * (stride + 1)
        raw[dst] = 0
        raw[dst + 1 : dst + 1 + stride] = rgb[src : src + stride]

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n")
        fh.write(_png_chunk(b"IHDR", ihdr))
        fh.write(_png_chunk(b"IDAT", idat))
        fh.write(_png_chunk(b"IEND", b""))


# ---------------------------------------------------------------------------
# Retina scaling & perceptual metrics
# ---------------------------------------------------------------------------


def retina_scale(w: int, h: int, rw: int, rh: int) -> Optional[int]:
    """Exact integer factor between candidate (w, h) and reference (rw, rh)."""
    if w >= rw and w % rw == 0 and h == rh * (w // rw):
        return w // rw
    if rw >= w and rw % w == 0 and rh == h * (rw // w):
        return rw // w
    return None


def downsample_rgb(rgb: bytearray, w: int, h: int, scale: int) -> Tuple[int, int, bytearray]:
    if scale <= 1:
        return w, h, rgb
    tw, th = w // scale, h // scale
    if _np is not None:
        arr = _np.frombuffer(rgb, dtype=_np.uint8).reshape(th, scale, tw, scale, 3)
        down = arr.mean(axis=(1, 3)).round().astype(_np.uint8)
        return tw, th, bytearray(down.tobytes())

    out = bytearray(tw * th * 3)
    area = scale * scale
    half = area // 2
    row_stride = w * 3
    for ty in range(th):
        y0 = ty * scale
        for tx in range(tw):
            x0 = tx * scale * 3
            sr = sg = sb = 0
            for dy in range(scale):
                base = (y0 + dy) * row_stride + x0
                for dx in range(scale):
                    p = base + dx * 3
                    sr += rgb[p]
                    sg += rgb[p + 1]
                    sb += rgb[p + 2]
            dst = (ty * tw + tx) * 3
            out[dst] = (sr + half) // area
            out[dst + 1] = (sg + half) // area
            out[dst + 2] = (sb + half) // area
    return tw, th, out


# Precomputed LUTs for fast pure-Python perceptual CIE Lab Delta-E fallback.
_SRGB_LUT: List[float] = [
    (c / 255.0) / 12.92
    if (c / 255.0) <= 0.04045
    else ((c / 255.0 + 0.055) / 1.055) ** 2.4
    for c in range(256)
]

_CBRT_LUT_SIZE = 4096
_CBRT_LUT_MAX = 1.05
_LAB_EPS = 216.0 / 24389.0
_LAB_K = 24389.0 / 27.0


def _lab_f(t: float) -> float:
    return t ** (1.0 / 3.0) if t > _LAB_EPS else (_LAB_K * t + 16.0) / 116.0


_CBRT_LUT: List[float] = [
    _lab_f((i / (_CBRT_LUT_SIZE - 1)) * _CBRT_LUT_MAX)
    for i in range(_CBRT_LUT_SIZE)
]


def _compute_lab_fallback_python(
    ref_rgb: bytearray, cand_rgb: bytearray, w: int, h: int
) -> Tuple[List[float], float, float]:
    n_px = w * h
    if ref_rgb == cand_rgb:
        return [0.0] * n_px, 0.0, 0.0

    err_map = [0.0] * n_px
    srgb_lut = _SRGB_LUT
    cbrt_lut = _CBRT_LUT
    lut_scale = (_CBRT_LUT_SIZE - 1) / _CBRT_LUT_MAX
    lut_max_idx = _CBRT_LUT_SIZE - 1
    sqrt = math.sqrt
    total = 0.0
    max_e = 0.0

    for px in range(n_px):
        i = px * 3
        rr = ref_rgb[i]
        rg = ref_rgb[i + 1]
        rb = ref_rgb[i + 2]
        cr = cand_rgb[i]
        cg = cand_rgb[i + 1]
        cb = cand_rgb[i + 2]
        if rr == cr and rg == cg and rb == cb:
            continue

        lr = srgb_lut[rr]
        lg = srgb_lut[rg]
        lb = srgb_lut[rb]
        x1 = (0.4124564 * lr + 0.3575761 * lg + 0.1804375 * lb) / 0.95047
        y1 = 0.2126729 * lr + 0.7151522 * lg + 0.0721750 * lb
        z1 = (0.0193339 * lr + 0.1191920 * lg + 0.9503041 * lb) / 1.08883

        lr2 = srgb_lut[cr]
        lg2 = srgb_lut[cg]
        lb2 = srgb_lut[cb]
        x2 = (0.4124564 * lr2 + 0.3575761 * lg2 + 0.1804375 * lb2) / 0.95047
        y2 = 0.2126729 * lr2 + 0.7151522 * lg2 + 0.0721750 * lb2
        z2 = (0.0193339 * lr2 + 0.1191920 * lg2 + 0.9503041 * lb2) / 1.08883

        ix1 = int(x1 * lut_scale)
        iy1 = int(y1 * lut_scale)
        iz1 = int(z1 * lut_scale)
        ix2 = int(x2 * lut_scale)
        iy2 = int(y2 * lut_scale)
        iz2 = int(z2 * lut_scale)

        fx1 = cbrt_lut[ix1 if ix1 <= lut_max_idx else lut_max_idx]
        fy1 = cbrt_lut[iy1 if iy1 <= lut_max_idx else lut_max_idx]
        fz1 = cbrt_lut[iz1 if iz1 <= lut_max_idx else lut_max_idx]
        fx2 = cbrt_lut[ix2 if ix2 <= lut_max_idx else lut_max_idx]
        fy2 = cbrt_lut[iy2 if iy2 <= lut_max_idx else lut_max_idx]
        fz2 = cbrt_lut[iz2 if iz2 <= lut_max_idx else lut_max_idx]

        dl = 116.0 * (fy1 - fy2)
        da = 500.0 * ((fx1 - fy1) - (fx2 - fy2))
        db = 200.0 * ((fy1 - fz1) - (fy2 - fz2))

        de = sqrt(dl * dl + da * da + db * db) / 100.0
        if de > 1.0:
            de = 1.0
        err_map[px] = de
        total += de
        if de > max_e:
            max_e = de

    return err_map, total / n_px, max_e


def _compute_lab_fallback_numpy(
    ref_rgb: bytearray, cand_rgb: bytearray, w: int, h: int
) -> Tuple[Sequence[float], float, float]:
    def to_lab(rgb_bytes: bytearray):
        srgb = _np.frombuffer(rgb_bytes, dtype=_np.uint8).reshape(h, w, 3).astype(_np.float32) / 255.0
        lin = _np.where(
            srgb <= 0.04045,
            srgb / 12.92,
            ((srgb + 0.055) / 1.055) ** 2.4,
        )
        r, g, b = lin[:, :, 0], lin[:, :, 1], lin[:, :, 2]
        x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047
        y = 0.2126729 * r + 0.7151522 * g + 0.0721750 * b
        z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883
        f = lambda t: _np.where(t > _LAB_EPS, _np.cbrt(t), (_LAB_K * t + 16.0) / 116.0)
        fx, fy, fz = f(x), f(y), f(z)
        l_star = 116.0 * fy - 16.0
        a_star = 500.0 * (fx - fy)
        b_star = 200.0 * (fy - fz)
        return l_star, a_star, b_star

    l1, a1, b1 = to_lab(ref_rgb)
    l2, a2, b2 = to_lab(cand_rgb)
    de = _np.sqrt((l1 - l2) ** 2 + (a1 - a2) ** 2 + (b1 - b2) ** 2) / 100.0
    err = _np.clip(de, 0.0, 1.0)
    return err.ravel(), float(_np.mean(err)), float(_np.max(err))


def compute_flip_map(
    ref_rgb: bytearray, cand_rgb: bytearray, w: int, h: int
) -> Tuple[str, Sequence[float], float, float]:
    if _flip is not None and _np is not None:
        ref_f = (
            _np.frombuffer(ref_rgb, dtype=_np.uint8)
            .reshape(h, w, 3)
            .astype(_np.float32)
            / 255.0
        )
        cand_f = (
            _np.frombuffer(cand_rgb, dtype=_np.uint8)
            .reshape(h, w, 3)
            .astype(_np.float32)
            / 255.0
        )
        err_map, mean_flip, _ = _flip.evaluate(ref_f, cand_f, "LDR", applyMagma=False)
        err_arr = _np.clip(_np.squeeze(_np.asarray(err_map, dtype=_np.float32)), 0.0, 1.0)
        return (
            "nvidia_flip",
            err_arr.ravel(),
            float(mean_flip),
            float(_np.max(err_arr)),
        )

    _warn_fallback_once()
    if _np is not None:
        err, mean_f, max_f = _compute_lab_fallback_numpy(ref_rgb, cand_rgb, w, h)
    else:
        err, mean_f, max_f = _compute_lab_fallback_python(ref_rgb, cand_rgb, w, h)
    return "perceptual_lab_delta_fallback", err, mean_f, max_f


def compute_ssim(ref_rgb: bytearray, cand_rgb: bytearray, w: int, h: int) -> float:
    if ref_rgb == cand_rgb:
        return 1.0
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    win = max(1, min(8, w, h))

    if _np is not None:
        r = _np.frombuffer(ref_rgb, dtype=_np.uint8).reshape(h, w, 3).astype(_np.float64)
        c = _np.frombuffer(cand_rgb, dtype=_np.uint8).reshape(h, w, 3).astype(_np.float64)
        ly1 = 0.299 * r[:, :, 0] + 0.587 * r[:, :, 1] + 0.114 * r[:, :, 2]
        ly2 = 0.299 * c[:, :, 0] + 0.587 * c[:, :, 1] + 0.114 * c[:, :, 2]
        bw, bh = w // win, h // win
        ly1 = ly1[: bh * win, : bw * win].reshape(bh, win, bw, win)
        ly2 = ly2[: bh * win, : bw * win].reshape(bh, win, bw, win)
        mx = ly1.mean(axis=(1, 3))
        my = ly2.mean(axis=(1, 3))
        vx = ((ly1 - mx[:, None, :, None]) ** 2).mean(axis=(1, 3))
        vy = ((ly2 - my[:, None, :, None]) ** 2).mean(axis=(1, 3))
        cv = ((ly1 - mx[:, None, :, None]) * (ly2 - my[:, None, :, None])).mean(axis=(1, 3))
        num = (2.0 * mx * my + c1) * (2.0 * cv + c2)
        den = (mx * mx + my * my + c1) * (vx + vy + c2)
        return float(_np.mean(num / den))

    luma1 = [
        0.299 * ref_rgb[i] + 0.587 * ref_rgb[i + 1] + 0.114 * ref_rgb[i + 2]
        for i in range(0, w * h * 3, 3)
    ]
    luma2 = [
        0.299 * cand_rgb[i] + 0.587 * cand_rgb[i + 1] + 0.114 * cand_rgb[i + 2]
        for i in range(0, w * h * 3, 3)
    ]
    inv_n = 1.0 / (win * win)
    vals = []
    for wy in range(0, h - win + 1, win):
        for wx in range(0, w - win + 1, win):
            sx = sy = sxx = syy = sxy = 0.0
            for j in range(win):
                row_off = (wy + j) * w + wx
                for i in range(win):
                    x = luma1[row_off + i]
                    y = luma2[row_off + i]
                    sx += x
                    sy += y
                    sxx += x * x
                    syy += y * y
                    sxy += x * y
            mx = sx * inv_n
            my = sy * inv_n
            vx = max(0.0, sxx * inv_n - mx * mx)
            vy = max(0.0, syy * inv_n - my * my)
            cv = sxy * inv_n - mx * my
            vals.append(
                ((2.0 * mx * my + c1) * (2.0 * cv + c2))
                / ((mx * mx + my * my + c1) * (vx + vy + c2))
            )
    return sum(vals) / len(vals)


def flip_rgb_vertical(rgb: bytearray, w: int, h: int) -> bytearray:
    """Return a copy of RGB buffer with rows reversed top-to-bottom."""
    if _np is not None:
        arr = _np.frombuffer(rgb, dtype=_np.uint8).reshape(h, w, 3)
        return bytearray(arr[::-1].tobytes())
    row_bytes = w * 3
    out = bytearray(len(rgb))
    for y in range(h):
        src = (h - 1 - y) * row_bytes
        dst = y * row_bytes
        out[dst : dst + row_bytes] = rgb[src : src + row_bytes]
    return out


def compute_luma_stats(rgb: bytearray, w: int, h: int) -> Tuple[float, float]:
    """Return (mean_luma, std_luma) in 0..255."""
    n_px = w * h
    if n_px == 0:
        return 0.0, 0.0
    if _np is not None:
        arr = _np.frombuffer(rgb, dtype=_np.uint8).reshape(h, w, 3).astype(_np.float64)
        luma = 0.299 * arr[:, :, 0] + 0.587 * arr[:, :, 1] + 0.114 * arr[:, :, 2]
        return float(_np.mean(luma)), float(_np.std(luma))
    total = 0.0
    total_sq = 0.0
    for i in range(0, n_px * 3, 3):
        y = 0.299 * rgb[i] + 0.587 * rgb[i + 1] + 0.114 * rgb[i + 2]
        total += y
        total_sq += y * y
    mean_y = total / n_px
    var_y = max(0.0, total_sq / n_px - mean_y * mean_y)
    return mean_y, math.sqrt(var_y)


# Inferno-like perceptual heatmap LUT (256 RGB triplets).
_INFERNO_STOPS = (
    (0.00, (0, 0, 4)),
    (0.20, (59, 15, 112)),
    (0.45, (140, 41, 129)),
    (0.65, (222, 73, 104)),
    (0.85, (254, 159, 109)),
    (1.00, (252, 253, 191)),
)


def _build_heatmap_lut() -> List[Tuple[int, int, int]]:
    lut: List[Tuple[int, int, int]] = []
    for i in range(256):
        t = i / 255.0
        for idx in range(len(_INFERNO_STOPS) - 1):
            t0, c0 = _INFERNO_STOPS[idx]
            t1, c1 = _INFERNO_STOPS[idx + 1]
            if t <= t1:
                u = (t - t0) / max(1e-9, t1 - t0)
                lut.append(
                    (
                        int(round(c0[0] + u * (c1[0] - c0[0]))),
                        int(round(c0[1] + u * (c1[1] - c0[1]))),
                        int(round(c0[2] + u * (c1[2] - c0[2]))),
                    )
                )
                break
    return lut


_HEATMAP_LUT = _build_heatmap_lut()


def render_three_panel_png(
    out_path: str,
    ref_rgb: bytearray,
    cand_rgb: bytearray,
    err_map: Sequence[float],
    w: int,
    h: int,
) -> None:
    """Write [ Reference | Candidate | FLIP Error Heatmap ] 3-panel PNG."""
    if _np is not None:
        lut = _np.array(_HEATMAP_LUT, dtype=_np.uint8)
        idx = _np.clip(_np.rint(_np.asarray(err_map) * 255.0), 0, 255).astype(_np.uint8)
        heat = lut[idx].reshape(h, w, 3)
        ref_arr = _np.frombuffer(ref_rgb, dtype=_np.uint8).reshape(h, w, 3)
        cand_arr = _np.frombuffer(cand_rgb, dtype=_np.uint8).reshape(h, w, 3)
        panel = _np.concatenate([ref_arr, cand_arr, heat], axis=1)
        write_png_rgb(out_path, w * 3, h, panel.tobytes())
        return

    lut = _HEATMAP_LUT
    heat_rgb = bytearray(w * h * 3)
    for px, val in enumerate(err_map):
        idx = int(val * 255.0 + 0.5)
        if idx < 0:
            idx = 0
        elif idx > 255:
            idx = 255
        r, g, b = lut[idx]
        d = px * 3
        heat_rgb[d] = r
        heat_rgb[d + 1] = g
        heat_rgb[d + 2] = b

    row_bytes = w * 3
    total_stride = row_bytes * 3
    panel = bytearray(total_stride * h)
    for y in range(h):
        src = y * row_bytes
        dst = y * total_stride
        panel[dst : dst + row_bytes] = ref_rgb[src : src + row_bytes]
        panel[dst + row_bytes : dst + 2 * row_bytes] = cand_rgb[src : src + row_bytes]
        panel[dst + 2 * row_bytes : dst + 3 * row_bytes] = heat_rgb[src : src + row_bytes]

    write_png_rgb(out_path, w * 3, h, bytes(panel))


# ---------------------------------------------------------------------------
# Scene matching & CLI
# ---------------------------------------------------------------------------


def _scan_images(directory: str) -> Dict[str, str]:
    priority = {ext: i for i, ext in enumerate(IMAGE_EXTS)}
    best: Dict[str, Tuple[int, str]] = {}
    for entry in os.scandir(directory):
        if not entry.is_file():
            continue
        stem, ext = os.path.splitext(entry.name)
        ext_low = ext.lower()
        if ext_low not in priority or not stem:
            continue
        prio = priority[ext_low]
        prev = best.get(stem)
        if prev is None or prio < prev[0]:
            best[stem] = (prio, entry.path)
    return {stem: path for stem, (_, path) in best.items()}


def _parse_unit_float(raw: str, flag: str) -> float:
    try:
        v = float(raw)
    except ValueError as exc:
        raise argparse.ArgumentTypeError("invalid %s %r" % (flag, raw)) from exc
    if not math.isfinite(v) or v < 0.0 or v > 1.0:
        raise argparse.ArgumentTypeError("%s must be within 0..1, got %r" % (flag, raw))
    return v


def _parse_max_flip(raw: str) -> float:
    return _parse_unit_float(raw, "--max-flip")


def _parse_min_ssim(raw: str) -> float:
    return _parse_unit_float(raw, "--min-ssim")


def parse_args(argv: Optional[Sequence[str]] = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description="Compute NVIDIA FLIP (or perceptual Lab fallback) + SSIM + 3-panel heatmaps."
    )
    p.add_argument("--ref-dir", required=True, help="Directory with reference screenshots")
    p.add_argument("--cand-dir", required=True, help="Directory with candidate screenshots")
    p.add_argument("--out-dir", required=True, help="Output directory for heatmaps and JSON")
    p.add_argument(
        "--max-flip",
        type=_parse_max_flip,
        default=DEFAULT_MAX_FLIP,
        help="Maximum allowed mean_flip within 0..1 (default: %.2f)" % DEFAULT_MAX_FLIP,
    )
    p.add_argument(
        "--min-ssim",
        type=_parse_min_ssim,
        default=DEFAULT_MIN_SSIM,
        help="Minimum allowed SSIM within 0..1 (default: %.2f)" % DEFAULT_MIN_SSIM,
    )
    p.add_argument(
        "--scene",
        action="append",
        default=[],
        help="Scene stem filter (repeatable; default: all matched scenes)",
    )
    p.add_argument(
        "--json",
        action="store_true",
        help="Print visual_diff.json payload to stdout",
    )
    return p.parse_args(argv)


def compare_dirs(
    ref_dir: str,
    cand_dir: str,
    out_dir: str,
    max_flip: float = DEFAULT_MAX_FLIP,
    scenes_filter: Optional[Sequence[str]] = None,
    min_ssim: float = DEFAULT_MIN_SSIM,
) -> Tuple[int, dict]:
    if not os.path.isdir(ref_dir):
        sys.stderr.write("xr-dev: visual_diff_flip: ref-dir not found: %s\n" % ref_dir)
        return 2, {}
    if not os.path.isdir(cand_dir):
        sys.stderr.write("xr-dev: visual_diff_flip: cand-dir not found: %s\n" % cand_dir)
        return 2, {}

    refs = _scan_images(ref_dir)
    cands = _scan_images(cand_dir)

    if scenes_filter:
        seen = set()
        target_scenes: List[str] = []
        for s in scenes_filter:
            if s not in seen:
                seen.add(s)
                target_scenes.append(s)
    else:
        target_scenes = sorted(set(refs.keys()) & set(cands.keys()))
        if not target_scenes:
            sys.stderr.write(
                "xr-dev: visual_diff_flip: 0 matched scenes between %s and %s\n"
                % (ref_dir, cand_dir)
            )
            return 2, {}

    os.makedirs(out_dir, exist_ok=True)

    scene_reports = []
    methods_used = set()
    overall_pass = True

    for scene_id in target_scenes:
        ref_path = refs.get(scene_id)
        cand_path = cands.get(scene_id)
        if ref_path is None or cand_path is None:
            overall_pass = False
            if ref_path is None and cand_path is None:
                err = "missing_ref_and_cand"
            elif ref_path is None:
                err = "missing_ref"
            else:
                err = "missing_cand"
            scene_reports.append(
                {
                    "id": scene_id,
                    "method": None,
                    "mean_flip": None,
                    "mean_flip_y_flipped": None,
                    "y_flip_ratio": None,
                    "y_axis_inverted": False,
                    "max_flip": None,
                    "ssim": None,
                    "ref_mean_luma": None,
                    "cand_mean_luma": None,
                    "ref_std_luma": None,
                    "cand_std_luma": None,
                    "black_or_flat_screen": False,
                    "heatmap_path": None,
                    "pass": False,
                    "error": err,
                }
            )
            continue
        try:
            rw, rh, ref_rgb = decode_image(ref_path)
            cw, ch, cand_rgb = decode_image(cand_path)
            if (cw, ch) != (rw, rh):
                scale = retina_scale(cw, ch, rw, rh)
                if scale is None:
                    raise ValueError(
                        "size %dx%d != reference %dx%d" % (cw, ch, rw, rh)
                    )
                if cw > rw:
                    cw, ch, cand_rgb = downsample_rgb(cand_rgb, cw, ch, scale)
                else:
                    rw, rh, ref_rgb = downsample_rgb(ref_rgb, rw, rh, scale)

            method, err_map, mean_flip, max_err = compute_flip_map(
                ref_rgb, cand_rgb, rw, rh
            )
            cand_y_flipped = flip_rgb_vertical(cand_rgb, rw, rh)
            _, _, mean_flip_y_flipped, _ = compute_flip_map(
                ref_rgb, cand_y_flipped, rw, rh
            )
            if mean_flip <= 1e-9 and mean_flip_y_flipped <= 1e-9:
                y_flip_ratio = 1.0
            else:
                y_flip_ratio = mean_flip_y_flipped / max(mean_flip, 1e-9)
            y_axis_inverted = bool(
                mean_flip > max_flip
                and (mean_flip_y_flipped < mean_flip * 0.6 or mean_flip_y_flipped < max_flip)
            )

            ref_mean_luma, ref_std_luma = compute_luma_stats(ref_rgb, rw, rh)
            cand_mean_luma, cand_std_luma = compute_luma_stats(cand_rgb, rw, rh)
            black_or_flat_screen = bool(
                (cand_mean_luma < 2.0 and ref_mean_luma > 10.0)
                or (cand_std_luma < 0.5 and ref_std_luma > 5.0)
            )

            ssim_val = compute_ssim(ref_rgb, cand_rgb, rw, rh)
            heatmap_path = os.path.abspath(os.path.join(out_dir, scene_id + "_diff.png"))
            render_three_panel_png(heatmap_path, ref_rgb, cand_rgb, err_map, rw, rh)

            passed = (
                (mean_flip <= max_flip)
                and (ssim_val >= min_ssim)
                and (not y_axis_inverted)
                and (not black_or_flat_screen)
            )
            if not passed:
                overall_pass = False
            methods_used.add(method)
            scene_reports.append(
                {
                    "id": scene_id,
                    "method": method,
                    "mean_flip": round(mean_flip, 6),
                    "mean_flip_y_flipped": round(mean_flip_y_flipped, 6),
                    "y_flip_ratio": round(y_flip_ratio, 6),
                    "y_axis_inverted": y_axis_inverted,
                    "max_flip": round(max_err, 6),
                    "ssim": round(ssim_val, 6),
                    "ref_mean_luma": round(ref_mean_luma, 3),
                    "cand_mean_luma": round(cand_mean_luma, 3),
                    "ref_std_luma": round(ref_std_luma, 3),
                    "cand_std_luma": round(cand_std_luma, 3),
                    "black_or_flat_screen": black_or_flat_screen,
                    "heatmap_path": heatmap_path,
                    "pass": passed,
                }
            )
        except Exception as exc:
            overall_pass = False
            scene_reports.append(
                {
                    "id": scene_id,
                    "method": None,
                    "mean_flip": None,
                    "mean_flip_y_flipped": None,
                    "y_flip_ratio": None,
                    "y_axis_inverted": False,
                    "max_flip": None,
                    "ssim": None,
                    "ref_mean_luma": None,
                    "cand_mean_luma": None,
                    "ref_std_luma": None,
                    "cand_std_luma": None,
                    "black_or_flat_screen": False,
                    "heatmap_path": None,
                    "pass": False,
                    "error": str(exc)[:300],
                }
            )

    if len(methods_used) == 1:
        top_method = next(iter(methods_used))
    elif "nvidia_flip" in methods_used:
        top_method = "nvidia_flip"
    elif not methods_used:
        top_method = "nvidia_flip" if _flip is not None else "perceptual_lab_delta_fallback"
    else:
        top_method = "perceptual_lab_delta_fallback"

    report = {
        "version": 1,
        "method": top_method,
        "max_flip_threshold": max_flip,
        "min_ssim_threshold": min_ssim,
        "overall_pass": overall_pass,
        "scenes": scene_reports,
    }
    json_path = os.path.join(out_dir, "visual_diff.json")
    with open(json_path + ".tmp", "w", encoding="utf-8") as fh:
        json.dump(report, fh, indent=2)
        fh.write("\n")
    os.replace(json_path + ".tmp", json_path)

    return (0 if overall_pass else 1), report


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = parse_args(argv)
    code, report = compare_dirs(
        ref_dir=args.ref_dir,
        cand_dir=args.cand_dir,
        out_dir=args.out_dir,
        max_flip=args.max_flip,
        scenes_filter=args.scene,
        min_ssim=args.min_ssim,
    )
    if args.json and report:
        sys.stdout.write(json.dumps(report, indent=2) + "\n")
        sys.stdout.flush()
    return code


if __name__ == "__main__":
    sys.exit(main())
