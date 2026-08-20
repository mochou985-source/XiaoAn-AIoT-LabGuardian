from __future__ import annotations

from pathlib import Path

import docx
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Pt


DOC = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_详尽版.docx")
OUT = Path(r"C:\Users\1\Desktop\物联网竞赛\小安AIoT实验智护系统_设计文档_详尽版_可更新目录.docx")


def set_font(run, size=10.5, bold=False):
    run.font.name = "宋体"
    run._element.rPr.rFonts.set(qn("w:eastAsia"), "宋体")
    run._element.rPr.rFonts.set(qn("w:ascii"), "Times New Roman")
    run._element.rPr.rFonts.set(qn("w:hAnsi"), "Times New Roman")
    run.font.size = Pt(size)
    run.bold = bold


def remove_paragraph(paragraph):
    el = paragraph._element
    el.getparent().remove(el)


def add_toc_field(paragraph):
    paragraph.text = ""
    paragraph.alignment = 0

    begin = OxmlElement("w:fldChar")
    begin.set(qn("w:fldCharType"), "begin")

    instr = OxmlElement("w:instrText")
    instr.set(qn("xml:space"), "preserve")
    instr.text = r'TOC \o "1-3" \h \z \u'

    separate = OxmlElement("w:fldChar")
    separate.set(qn("w:fldCharType"), "separate")

    placeholder = OxmlElement("w:t")
    placeholder.text = "请在 Word 中右键选择“更新域”，生成最新目录。"

    end = OxmlElement("w:fldChar")
    end.set(qn("w:fldCharType"), "end")

    r1 = paragraph.add_run()
    r1._r.append(begin)
    r2 = paragraph.add_run()
    r2._r.append(instr)
    r3 = paragraph.add_run()
    r3._r.append(separate)
    r4 = paragraph.add_run()
    r4._r.append(placeholder)
    set_font(r4, 10.5)
    r5 = paragraph.add_run()
    r5._r.append(end)


def set_update_fields(doc):
    settings = doc.settings.element
    update = settings.find(qn("w:updateFields"))
    if update is None:
        update = OxmlElement("w:updateFields")
        settings.append(update)
    update.set(qn("w:val"), "true")


def main():
    doc = docx.Document(DOC)
    set_update_fields(doc)

    toc_title_idx = None
    first_body_idx = None
    for i, p in enumerate(doc.paragraphs):
        text = p.text.strip()
        if text == "目  录":
            toc_title_idx = i
        if toc_title_idx is not None and i > toc_title_idx and text == "设计需求分析":
            first_body_idx = i
            break

    if toc_title_idx is None or first_body_idx is None:
        raise RuntimeError("Cannot locate TOC block.")

    toc_title = doc.paragraphs[toc_title_idx]
    for r in toc_title.runs:
        set_font(r, 16, True)

    # Remove old manual/static TOC lines between title and first body heading.
    for p in list(doc.paragraphs[toc_title_idx + 1:first_body_idx]):
        remove_paragraph(p)

    # Insert one TOC field paragraph right after the title.
    new_p_el = OxmlElement("w:p")
    toc_title._p.addnext(new_p_el)
    new_p = docx.text.paragraph.Paragraph(new_p_el, toc_title._parent)
    add_toc_field(new_p)

    doc.save(OUT)
    print(OUT)


if __name__ == "__main__":
    main()
