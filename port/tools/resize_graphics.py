"""Area filter for 3/4-scale PSP assets."""
from functools import lru_cache


@lru_cache(maxsize=256)
def weights(source, target):
    spans = []
    for i in range(target):
        lo, hi = i * source, (i + 1) * source
        spans.append([(j, min(hi, (j + 1) * target) - max(lo, j * target))
                      for j in range(lo // target, (hi - 1) // target + 1)])
    return spans


def scale_size(size):
    return max(1, (size * 3 + 2) // 4)


def resize_rgba(raw, w, h):
    # Area average in premultiplied alpha, stored as straight RGBA for SDL.
    new_w, new_h = scale_size(w), scale_size(h)
    if (new_w, new_h) == (w, h):
        return raw
    columns = weights(w, new_w)
    area = w * h
    result = bytearray(new_w * new_h * 4)
    p = 0
    for rows in weights(h, new_h):
        stride_weights = [(y * w * 4, dy) for y, dy in rows]
        for cols in columns:
            blue = green = red = alpha = 0
            for stride, dy in stride_weights:
                for x, dx in cols:
                    i = stride + x * 4
                    covered = raw[i + 3] * dx * dy
                    alpha += covered
                    blue += raw[i] * covered
                    green += raw[i + 1] * covered
                    red += raw[i + 2] * covered
            if alpha:
                half = alpha // 2
                result[p] = (blue + half) // alpha
                result[p + 1] = (green + half) // alpha
                result[p + 2] = (red + half) // alpha
                result[p + 3] = (alpha + area // 2) // area
            p += 4
    return result
