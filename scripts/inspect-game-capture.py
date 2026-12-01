"""Decode a GPU screenshot for viewing; retain the original pixel data in DDS."""
import argparse
import json
import math
from pathlib import Path
import struct

from PIL import Image, ImageStat


def load_capture(path):
    try:
        with Image.open(path) as source:
            return source.convert("RGB"), "as stored"
    except NotImplementedError:
        data = path.read_bytes()
        if len(data) < 128 or data[:4] != b"DDS " or struct.unpack_from("<I", data, 84)[0] != 113:
            raise
        height, width, pitch = struct.unpack_from("<III", data, 12)
        if not 0 < width <= 32768 or not 0 < height <= 32768:
            raise ValueError("Invalid DDS dimensions")
        pitch = max(pitch, width * 8)
        if len(data) < 128 + pitch * height:
            raise ValueError("Truncated RGBA16F DDS")

        def srgb(value):
            value = min(max(value, 0.0), 1.0) if math.isfinite(value) else 0.0
            encoded = value * 12.92 if value <= 0.0031308 else 1.055 * value ** (1.0 / 2.4) - 0.055
            return round(encoded * 255)

        pixels = bytearray(width * height * 3)
        for y in range(height):
            row = memoryview(data)[128 + y * pitch:128 + y * pitch + width * 8]
            for x, (r, g, b, _) in enumerate(struct.iter_unpack("<eeee", row)):
                offset = (y * width + x) * 3
                pixels[offset:offset + 3] = bytes((srgb(r), srgb(g), srgb(b)))
        return Image.frombytes("RGB", (width, height), bytes(pixels)), "linear RGBA16F to sRGB preview"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("screenshot", type=Path)
    args = parser.parse_args()
    image, transfer = load_capture(args.screenshot)
    with image:
        # Present images are SDR RGB; discard unused alpha rather than displaying
        # a fully transparent capture as an apparently empty screenshot.
        target = args.screenshot.with_suffix(".png")
        image.save(target)
        extrema = image.getextrema()
        maximum = max(high for _, high in extrema)
        uniform = all(low == high for low, high in extrema)
        content = "black" if maximum <= 1 else "uniform" if uniform else "nonuniform"
        print(json.dumps({
            "png": str(target.resolve()), "width": image.width, "height": image.height,
            "content": content, "extrema": extrema, "meanRgb": ImageStat.Stat(image).mean,
            "previewTransfer": transfer,
        }))


if __name__ == "__main__":
    main()
