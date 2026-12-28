<!-- Office | refresh | Convert documents | converter convert word excel powerpoint pdf docx xlsx pptx odt ods odp rtf epub html markdown csv jpg png doc xls ppt old document picture merge join wmf emf -->
# Convert documents

[Vectra Converter](run:converter) turns every kind of document into another kind. Drop files or a whole folder on the window, choose on the right what they shall become, and press *Convert*. The new files lie next to the old ones, or in a folder that you choose. The old files stay as they are, and nothing leaves this computer.

| From | To |
|---|---|
| Word (docx, doc), OpenDocument (odt), RTF, EPUB, web pages, Markdown, text | every kind below |
| Excel (xlsx, xls), OpenDocument (ods), csv, tsv | every kind below |
| PowerPoint (pptx, ppt), OpenDocument (odp) | every kind below |
| PDF | every kind below |
| Pictures (png, jpg, gif, bmp, tga, wmf, emf …) | PDF, documents, slides, png, jpg |

**To:** docx, odt, rtf, epub, html, md, txt · xlsx, ods, csv, tsv · pptx, odp · pdf · png, jpg.

## What happens on the way

- **PDF to Word or Excel**: the program finds the paragraphs, headings, lists and tables of the pages again. *Keep the exact look of PDF pages* puts every text at its place instead. A scanned page is only a picture; its text cannot be read.
- **Documents to slides**: every heading begins a slide. *Design* sets the look.
- **Tables**: *Only the tables* leaves the text around them out.
- **All files become one** joins documents, or puts many pictures into one PDF file.
- Files of Word, Excel and PowerPoint 97 to 2003 (doc, xls, ppt) can be read, but not written.
- What the other kind has no place for is listed under the new file: animations, macros, comments, tracked changes.

A PDF file with a password asks for it. Office files with a password cannot be opened.

## Fonts

Fonts of Microsoft are not free, so others stand for them that are exactly as wide; lines and pages break at the same places: Liberation Sans for Arial, Liberation Serif for Times New Roman, Liberation Mono for Courier New, Carlito for Calibri, Caladea for Cambria, Gelasio for Georgia. The documents keep the names of their own fonts.

## In the terminal

`converter --to pdf report.docx` makes `report.pdf`. `converter --to docx --out Letters/ *.doc` converts many files. `converter --help` lists the rest.
