#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""make_deck.py —— 把课件（PowerPoint / 希沃白板）转成 OBS 插件能直接播放的 deck 目录

用法:
    python3 make_deck.py 讲课稿.pptx -o 讲课稿.deck --dpi 150 --ms 5000
    python3 make_deck.py 课件.enbx  -o 课件.deck

产物:
    讲课稿.deck/
        manifest.json
        001.png 002.png ...

为什么不在插件里现场排版：.pptx 的版式（字体回退、图片裁切、SmartArt）靠自研
渲染器还原不了，交给 LibreOffice 转 PDF 再转帧最稳；转换是离线一次性的，
插件只负责按时间轴播帧，运行时零依赖。
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile


def die(msg):
    print("[make_deck] " + msg, file=sys.stderr)
    sys.exit(1)


def find_soffice():
    for name in ("soffice", "libreoffice", "soffice.exe"):
        p = shutil.which(name)
        if p:
            return p
    # Windows 常见安装位置
    for cand in (
        r"C:\Program Files\LibreOffice\program\soffice.exe",
        r"C:\Program Files (x86)\LibreOffice\program\soffice.exe",
    ):
        if os.path.exists(cand):
            return cand
    return None


def office_to_pdf(src, workdir):
    soffice = find_soffice()
    if not soffice:
        die("找不到 LibreOffice（soffice）。请先安装 LibreOffice，并把 soffice 加进 PATH。")
    print("[make_deck] LibreOffice 转 PDF …（大文件可能要几分钟）")
    subprocess.run(
        [soffice, "--headless", "--norestore", "--convert-to", "pdf", "--outdir", workdir, src],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    base = os.path.splitext(os.path.basename(src))[0] + ".pdf"
    pdf = os.path.join(workdir, base)
    if not os.path.exists(pdf):
        die("PDF 没生成出来：" + pdf)
    return pdf


def pdf_to_pngs(pdf, outdir, dpi):
    """优先用 PyMuPDF（跨平台、无外部命令）；退化到 pdftoppm。"""
    try:
        import fitz  # PyMuPDF
    except ImportError:
        fitz = None

    names = []
    if fitz is not None:
        doc = fitz.open(pdf)
        zoom = dpi / 72.0
        mat = fitz.Matrix(zoom, zoom)
        for i, page in enumerate(doc, 1):
            pix = page.get_pixmap(matrix=mat, alpha=False)
            name = "%03d.png" % i
            pix.save(os.path.join(outdir, name))
            names.append(name)
        doc.close()
        return names

    pdftoppm = shutil.which("pdftoppm")
    if not pdftoppm:
        die("既没有 PyMuPDF 也没有 pdftoppm。装一个：pip install pymupdf")
    prefix = os.path.join(outdir, "s")
    subprocess.run([pdftoppm, "-png", "-r", str(dpi), pdf, prefix], check=True)
    prefix_base = os.path.basename(prefix)
    for f in sorted(os.listdir(outdir)):
        if f.startswith(prefix_base) and f.endswith(".png"):
            num = f[len(prefix_base):].lstrip("-_").split(".")[0]
            new = "%03d.png" % int(num)
            os.rename(os.path.join(outdir, f), os.path.join(outdir, new))
            names.append(new)
    return names


def convert_office(src, outdir, dpi, ms):
    with tempfile.TemporaryDirectory() as td:
        pdf = office_to_pdf(src, td)
        names = pdf_to_pngs(pdf, outdir, dpi)
    if not names:
        die("没转出任何页")
    return names, ms


def convert_enbx(src, outdir, dpi, ms):
    """希沃白板 5 课件：本质是 zip 容器。

    里面的页面是私有的互动数据结构，没有公开的渲染规范，所以这里只做
    「把内嵌的图片素材按体积降序取出来当页」这种尽力而为的兜底，
    真正的还原度取决于课件本身是"图片拼的"还是"控件拼的"。
    """
    if not zipfile.is_zipfile(src):
        die("这个 .enbx 不是 zip 容器，可能不是希沃白板 5 的课件格式")
    names = []
    with zipfile.ZipFile(src) as z:
        media = [n for n in z.namelist()
                 if n.lower().endswith((".png", ".jpg", ".jpeg")) and not n.endswith("/")]
        media.sort(key=lambda n: z.getinfo(n).file_size, reverse=True)
        if not media:
            die("课件里没有找到任何图片素材，无法静态化")
        print("[make_deck] 注意：.enbx 是私有格式，只能按内嵌图片兜底提取，"
              "互动控件、动画、音频都拿不到。")
        for i, n in enumerate(media[:200], 1):
            ext = os.path.splitext(n)[1].lower()
            name = "%03d%s" % (i, ext)
            with z.open(n) as fsrc, open(os.path.join(outdir, name), "wb") as fdst:
                shutil.copyfileobj(fsrc, fdst)
            names.append(name)
    return names, ms


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src", help="源课件：.pptx/.ppt/.odp/.enbx")
    ap.add_argument("-o", "--out", required=True, help="输出目录，建议以 .deck 结尾")
    ap.add_argument("--dpi", type=int, default=150, help="渲染分辨率（默认 150 dpi）")
    ap.add_argument("--ms", type=int, default=5000, help="每页停留毫秒（默认 5000）")
    args = ap.parse_args()

    src = os.path.abspath(args.src)
    out = os.path.abspath(args.out)
    if not os.path.exists(src):
        die("源文件不存在：" + src)

    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out, exist_ok=True)

    ext = os.path.splitext(src)[1].lower()
    if ext in (".pptx", ".ppt", ".odp", ".ppsx", ".key"):
        names, ms = convert_office(src, out, args.dpi, args.ms)
    elif ext in (".enbx", ".enbs"):
        names, ms = convert_enbx(src, out, args.dpi, args.ms)
    else:
        die("不认识的扩展名：" + ext)

    # 取第一页尺寸写进 manifest
    try:
        from PIL import Image
        with Image.open(os.path.join(out, names[0])) as im:
            w, h = im.size
    except Exception:
        w = h = 0

    manifest = {
        "title": os.path.splitext(os.path.basename(src))[0],
        "source": os.path.basename(src),
        "w": w,
        "h": h,
        "pages": [{"img": n, "ms": ms} for n in names],
    }
    with open(os.path.join(out, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=1)

    print("[make_deck] 完成：%d 页 -> %s" % (len(names), out))


if __name__ == "__main__":
    main()
