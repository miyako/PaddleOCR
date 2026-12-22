#!/usr/bin/env python3
"""Render the OCR fixtures. The images are original works under this
repository's MIT license; the fonts (SIL OFL 1.1) are pinned, not redistributed.

  python3 tests/corpus/generate.py --fonts <folder>   # needs Pillow

Expected text lives in expected.json and is reviewed by hand, never rewritten here.
"""

import argparse
import hashlib
from pathlib import Path
import urllib.request

from PIL import Image, ImageDraw, ImageFont

COMMIT = "ba5b6e57f9ba58c967fbe54dafb5eaa12fcc77c9"
FONTS = {
    "NotoSansJP": ("ofl/notosansjp/NotoSansJP%5Bwght%5D.ttf",
                   "c2f3b4d463500a2ddcd3849cded1fceeb9fd6d1c32e6cbecd568453ba50fc68f"),
    "NotoSansSC": ("ofl/notosanssc/NotoSansSC%5Bwght%5D.ttf",
                   "a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da"),
}
OUT = Path(__file__).resolve().parent


def font(folder, name, size, weight=400):
    path, digest = FONTS[name]
    target = folder / f"{name}.ttf"
    if not target.is_file():
        folder.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(f"https://raw.githubusercontent.com/google/fonts/{COMMIT}/{path}") as response:
            target.write_bytes(response.read())
    if hashlib.sha256(target.read_bytes()).hexdigest() != digest:
        raise SystemExit(f"{target}: unexpected font")
    result = ImageFont.truetype(str(target), size)
    result.set_variation_by_axes([weight])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fonts", type=Path, required=True)
    folder = parser.parse_args().fonts
    jp = lambda size, weight=400: font(folder, "NotoSansJP", size, weight)
    sc = lambda size, weight=400: font(folder, "NotoSansSC", size, weight)

    def page(width, height, color="white"):
        image = Image.new("RGB", (width, height), color)
        return image, ImageDraw.Draw(image)

    def save(image, name, **options):
        image.save(OUT / name, **options)

    # Japanese receipt: values must be read across, not as a second column.
    receipt, draw = page(720, 900)
    draw.text((360, 40), "みどり食堂", font=jp(52, 700), fill="black", anchor="ma")
    draw.text((360, 130), "東京都渋谷区神南一丁目", font=jp(28), fill="black", anchor="ma")
    draw.text((360, 200), "領収書", font=jp(40, 600), fill="black", anchor="ma")
    rows = [("醤油ラーメン", "850円"), ("焼き餃子", "420円"), ("生ビール", "550円"), ("小計", "1,820円"),
            ("消費税", "182円"), ("合計", "2,002円")]
    for i, (item, price) in enumerate(rows):
        draw.text((60, 300 + 75 * i), item, font=jp(34), fill="black")
        draw.text((660, 300 + 75 * i), price, font=jp(34), fill="black", anchor="ra")
    draw.text((360, 800), "ありがとうございました", font=jp(30), fill="black", anchor="ma")
    save(receipt, "receipt-ja.png", optimize=True)

    letter, draw = page(1240, 900)
    for i, text in enumerate(["Dear Ms. Harper,", "Thank you for your order of 24 oak chairs.",
                              "The shipment leaves our warehouse on Monday, March 9,",
                              "and should arrive within five working days.",
                              "Please contact us if anything is missing.", "Kind regards,", "Daniel Reed"]):
        draw.text((90, 90 + 95 * i), text, font=jp(38), fill="black")
    save(letter, "letter-en.png", optimize=True)

    sign, draw = page(900, 420, "#1f5f3a")
    draw.text((450, 70), "请保持安静", font=sc(110, 700), fill="white", anchor="ma")
    draw.text((450, 260), "图书馆阅览室", font=sc(64, 500), fill="white", anchor="ma")
    save(sign, "sign-zh.png", optimize=True)

    mixed, draw = page(1240, 640)
    for i, text in enumerate(["PaddleOCR は多言語に対応しています。", "Version 3 は 2025 年に公開されました。",
                              "The quick brown fox jumps over the lazy dog.", "お問い合わせ: info@example.com"]):
        draw.text((80, 80 + 125 * i), text, font=jp(42), fill="black")
    save(mixed, "mixed-ja-en.png", optimize=True)
    save(mixed.rotate(180), "rotated-180.png", optimize=True)

    latin, draw = page(1240, 640)
    for i, text in enumerate(["Über den Wolken weht ein kühler Wind.", "Le café est déjà prêt à côté.",
                              "¿Dónde está la estación de autobús?", "Köszönöm szépen, jó éjszakát!"]):
        draw.text((80, 80 + 125 * i), text, font=jp(42), fill="black")
    save(latin, "latin.png", optimize=True)

    faint, draw = page(1000, 360, "#d9d9d9")
    draw.text((60, 70), "Low contrast scan sample", font=jp(44), fill="#b0b0b0")
    draw.text((60, 200), "薄い文字も読めます", font=jp(44), fill="#b0b0b0")
    save(faint, "low-contrast.png", optimize=True)

    save(page(640, 480)[0], "blank.png", optimize=True)

    line, draw = page(620, 60)
    draw.text((12, 4), "Invoice No. 2025-0417", font=jp(38), fill="black")
    save(line, "single-line.png", optimize=True)

    # Stored sideways with orientation 6: upright size is 700x300.
    photo, draw = page(700, 300)
    draw.text((50, 50), "Turn me upright", font=jp(52), fill="black")
    draw.text((50, 170), "正しい向き", font=jp(52), fill="black")
    exif = Image.Exif()
    exif[0x0112] = 6
    save(photo.rotate(90, expand=True), "exif-rotated.jpg", quality=92, exif=exif)

    columns, draw = page(1400, 900)
    draw.text((700, 50), "Two Column Layout", font=jp(54, 700), fill="black", anchor="ma")
    left = ["The first column begins here", "and continues down the page", "with several lines of text",
            "before the reader moves on."]
    right = ["The second column follows", "only after the first one is", "complete, as a person would",
             "naturally read this page."]
    for i in range(4):
        draw.text((70, 220 + 110 * i), left[i], font=jp(38), fill="black")
        draw.text((760, 220 + 110 * i), right[i], font=jp(38), fill="black")
    draw.text((700, 780), "Page 1 of 1", font=jp(32), fill="black", anchor="ma")
    save(columns, "two-columns.png", optimize=True)

    clear = Image.new("RGBA", (700, 160), (0, 0, 0, 0))
    ImageDraw.Draw(clear).text((40, 40), "Transparent background", font=jp(48), fill=(0, 0, 0, 255))
    save(clear, "transparent.png", optimize=True)


if __name__ == "__main__":
    main()
