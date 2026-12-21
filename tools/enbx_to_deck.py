#!/usr/bin/env python3
# enbx_to_deck.py —— 把希沃白板5 课件（.enbx）转成 OBS 源能吃的东西
#
# 关键发现：.enbx 就是**明文 ZIP**，而且是"已经渲染好的成品包"——
#   每页都自带一张整页 PNG（SlideThumbnails/Slide_N.png，1280x720），
#   所以完全不需要 soffice / 不用自己画，抽出来就是 100% 还原的帧。
#
# 用法:
#   python3 enbx_to_deck.py 课件.enbx -o 输出.deck [--ms 4000] [--fps 60]

import argparse
import json
import os
import re
import sys
import zipfile
import xml.etree.ElementTree as ET


def read_xml(z, name):
    return ET.fromstring(z.read(name).decode("utf-8-sig", "replace"))


def parse_enbx(path):
    z = zipfile.ZipFile(path)
    names = z.namelist()
    if "Board.xml" not in names:
        raise SystemExit("这个包里没有 Board.xml，可能不是希沃白板5 课件")

    board = read_xml(z, "Board.xml")
    w = int(float(board.findtext("SlideWidth") or 1280))
    h = int(float(board.findtext("SlideHeight") or 720))
    order = [(e.text or "").strip() for e in board.findall("Slides/Item")]

    # 收齐所有页：id -> (序号, xml 名)
    slides = {}
    for n in names:
        m = re.match(r"Slides/Slide_(\d+)\.xml$", n)
        if not m:
            continue
        idx = int(m.group(1))
        root = read_xml(z, n)
        sid = (root.findtext("Id") or "").strip()
        slides[sid] = (idx, root)

    # 按 Board.xml 的顺序排；Board 里没列的（容错）追加在后
    seq = []
    for sid in order:
        if sid in slides:
            seq.append(slides.pop(sid))
    for sid, v in sorted(slides.items(), key=lambda kv: kv[1][0]):
        seq.append(v)

    pages = []
    for i, (idx, root) in enumerate(seq):
        thumb = "SlideThumbnails/Slide_%d.png" % idx
        if thumb not in names:
            print("  第 %d 页缺整页图 %s，跳过" % (i + 1, thumb), file=sys.stderr)
            continue
        # 页面自身尺寸优先
        pw = int(float(root.findtext("Width") or w))
        ph = int(float(root.findtext("Height") or h))
        texts = []
        for t in root.iter("TextRun"):
            s = (t.findtext("Text") or "").strip()
            if s:
                texts.append(s)
        pages.append({
            "idx": idx,
            "png": thumb,
            "w": pw,
            "h": ph,
            "texts": texts,
            "elements": len(root.findall("Elements/*")),
        })
    return z, w, h, pages


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("enbx")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--ms", type=int, default=4000, help="每页停留毫秒")
    ap.add_argument("--fps", type=int, default=60)
    a = ap.parse_args()

    z, w, h, pages = parse_enbx(a.enbx)
    if not pages:
        raise SystemExit("没有解析出任何一页")

    os.makedirs(a.out, exist_ok=True)
    manifest = {
        "title": os.path.splitext(os.path.basename(a.enbx))[0],
        "source": "enbx",
        "w": w,
        "h": h,
        "fps": a.fps,
        "pages": [],
    }
    for i, p in enumerate(pages):
        fn = "frame_%05d.png" % i
        with open(os.path.join(a.out, fn), "wb") as f:
            f.write(z.read(p["png"]))
        manifest["pages"].append({
            "img": fn,
            "ms": a.ms,
            "texts": p["texts"][:4],
            "elements": p["elements"],
        })
        print("  第 %d 页 -> %s  %dx%d  元素 %d  文本块 %d"
              % (i + 1, fn, p["w"], p["h"], p["elements"], len(p["texts"])))

    with open(os.path.join(a.out, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
    print("完成：%d 页 -> %s" % (len(pages), a.out))


if __name__ == "__main__":
    main()
