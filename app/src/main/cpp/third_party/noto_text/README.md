# Text glyphs

`text_glyphs.inl` holds 20 x 20 one-bit pictures of 11770 characters drawn
from **Noto Sans CJK** 2.004 (Medium), and the Shift-JIS to Unicode table. The
picture cards and the desktop shell draw the game's Japanese, Chinese and
accented texts with them.

Font: (c) 2014-2021 Adobe, SIL Open Font License 1.1 (`OFL.txt`). Rebuild:
`tools/make_text_glyphs.py NotoSansCJK-Medium.ttc text_glyphs.inl`. No game font
or game data is in it.
