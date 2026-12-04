"""Generate small synthetic OOXML fixtures. No network or Office installation."""
from pathlib import Path
import sys
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
w = 'http://schemas.openxmlformats.org/wordprocessingml/2006/main'
x = 'http://schemas.openxmlformats.org/spreadsheetml/2006/main'
p = 'http://schemas.openxmlformats.org/presentationml/2006/main'
a = 'http://schemas.openxmlformats.org/drawingml/2006/main'
r = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'
rel_ns = 'http://schemas.openxmlformats.org/package/2006/relationships'


def rels(*items):
    rows = ''.join(f'<Relationship Id="{id_}" Type="{r}/{kind}" Target="{target}" {mode}/>'
                   for id_, kind, target, mode in items)
    return f'<Relationships xmlns="{rel_ns}">{rows}</Relationships>'


def make(name, entries):
    with ZipFile(out / name, 'w', ZIP_DEFLATED) as z:
        for path, content, *stored in entries:
            z.writestr(path, content, compress_type=ZIP_STORED if stored else ZIP_DEFLATED)


def word(body):
    return f'<w:document xmlns:w="{w}"><w:body>{body}</w:body></w:document>'


make('body.docx', [('word/media/ignored.bin', bytes(8 * 1024 * 1024), True),
                  ('word/document.xml', word('<w:p><w:r><w:t>正文 &amp; 实验</w:t><w:tab/><w:t>行内</w:t>'
                        '<w:br/><w:t>下一行</w:t></w:r><w:del><w:r><w:t>删除文字</w:t></w:r></w:del></w:p>'
                        '<w:tbl><w:tr><w:tc><w:p><w:r><w:t>表格文字</w:t></w:r></w:p></w:tc></w:tr></w:tbl>')),
                  ('word/header1.xml', '<never>页眉不能出现在正文</never>')])
make('book.xlsx', [('xl/workbook.xml', f'<workbook xmlns="{x}" xmlns:rel="{r}"><sheets>'
                      '<sheet name="二季度" sheetId="4" rel:id="rB"/><sheet name="一季度" sheetId="3" rel:id="rA"/>'
                      '<sheet name="外链" sheetId="2" rel:id="out"/><sheet name="越界" sheetId="1" rel:id="escape"/>'
                      '</sheets></workbook>'),
                   ('xl/_rels/workbook.xml.rels', rels(('rA', 'worksheet', 'worksheets/first.xml', ''),
                      ('rB', 'worksheet', '/xl/worksheets/second.xml', ''),
                      ('str', 'sharedStrings', 'strings.xml', ''),
                      ('out', 'worksheet', 'https://example.invalid/sheet.xml', 'TargetMode="External"'),
                      ('escape', 'worksheet', 'worksheets/../unsafe.xml', ''))),
                   ('xl/strings.xml', f'<sst xmlns="{x}"><si><t>共享文字</t></si><si><r><t>富</t></r>'
                      '<r><t>文本</t></r><rPh><t>拼音不显示</t></rPh></si></sst>'),
                   ('xl/worksheets/first.xml', f'<worksheet xmlns="{x}"><sheetData><row r="1">'
                      '<c r="A1" t="inlineStr"><is><t>行内字符串</t></is></c></row></sheetData></worksheet>'),
                   ('xl/worksheets/second.xml', f'<worksheet xmlns="{x}"><sheetData><row r="9">'
                      '<c r="A9" t="s"><v>0</v></c><c r="C9" t="s"><v>1</v></c>'
                      '<c r="D9" t="b"><v>1</v></c><c r="E9"><f>2+3</f><v>5</v></c>'
                      '<c r="F9"><f>WEBSERVICE(&quot;https://example.invalid/&quot;)</f></c>'
                      '</row></sheetData></worksheet>')])


def slide(title):
    return f'<p:sld xmlns:p="{p}" xmlns:a="{a}"><p:cSld><p:spTree><p:sp><p:txBody><a:p><a:r>' \
        f'<a:t>{title}</a:t></a:r><a:br/><a:r><a:t>第二行</a:t></a:r></a:p></p:txBody></p:sp></p:spTree></p:cSld></p:sld>'


make('slides.pptx', [('ppt/presentation.xml', f'<p:presentation xmlns:p="{p}" xmlns:r="{r}"><p:sldIdLst>'
                       '<p:sldId id="256" r:id="r9"/><p:sldId id="257" r:id="r1"/></p:sldIdLst></p:presentation>'),
                    ('ppt/_rels/presentation.xml.rels', rels(('r1', 'slide', 'slides/slide1.xml', ''),
                       ('r9', 'slide', 'slides/slide9.xml', ''))),
                    ('ppt/slides/slide1.xml', slide('演示第二页')), ('ppt/slides/slide9.xml', slide('演示第一页')),
                    ('ppt/notesSlides/notesSlide9.xml', '<notes>隐藏的备注</notes>')])
make('dtd.docx', [('word/document.xml', '<!DOCTYPE document [<!ENTITY bad SYSTEM "https://example.invalid/">]>' +
                   word('<w:p><w:r><w:t>&bad;</w:t></w:r></w:p>'))])
make('deep.docx', [('word/document.xml', word('<w:sdt>' * 600 + '</w:sdt>' * 600))])
make('oversize.docx', [('word/document.xml', word('<w:p><w:r><w:t>' + 'A' * (2 * 1024 * 1024) + '</w:t></w:r></w:p>'))])
make('truncated.docx', [('word/document.xml', word('<w:p><w:r><w:t>' + '中文' * 50000 + '</w:t></w:r></w:p>'))])
make('empty.docx', [('word/document.xml', word(''))])
make('broken.docx', [('word/document.xml', '<w:document><w:body')])
(out / 'locked.docx').write_bytes(bytes.fromhex('d0cf11e0a1b11ae1') + bytes(40))
(out / 'ready.txt').write_text('ok\n', encoding='utf-8')
