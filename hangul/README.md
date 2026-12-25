# X Hangul

Our own Korean font, with its own English letters, drawn here (manifest `OWN-FONTS.md`,
steps 2 and 3). `latin.txt` draws a–z, A–Z, 0–9 and the common signs in the same lines,
proportionally spaced, the figures all one width for columns. `hangul.txt` draws
each jamo as lines on a 100 x 100 box, with a form for each place it can be in (beside a
vertical vowel, above a horizontal one, in a mixed one, as a final, alone); `hangul_font`
places them by rule into all 11,172 modern syllables and writes a TrueType font, at a
weight (300, 400, 600, 700: the icons' four), with no outside tools:

    ninja -C out sdk/xrender/hangul_font
    out/sdk/xrender/hangul_font sdk/xrender/hangul/hangul.txt /tmp/x-hangul-400.ttf --weight=400
    out/sdk/xrender/font_sheet /tmp/sheet.png --name "X Hangul" \
        --regular /usr/local/share/fonts/dejavu/DejaVuSans.ttf,/tmp/x-hangul-400.ttf

Version 0.6 (2026-12-25; that day 0.1 without Latin, 0.2 without kerning, 0.3 and 0.4
before and after the first evenness check, 0.5 three times the size): monoline, round ends, as the icons; every syllable from the
rules alone, none corrected by hand yet. Not installed and not used by the desktop. It
has a space and the ideographic space, the signs of ASCII and a few more (€ £ ¥ ₩ ° ± × ÷ ½
… · • – — ‘ ’ “ ” ‹ › « »), the punctuation of Korean text (※ 〈 〉 「 」 、 。), and Western
Europe's letters (À to ÿ, built from a letter and a mark; ß Æ æ Ø ø). The kerning is a list of
pairs in latin.txt, in a classic `kern` table. Hanja and the rest come from the fonts behind it.

Known, to do: kerning for more pairs than the common ones; Œ œ; the Latin x-height may want
to be a little taller beside Hangul; the busiest syllables are still dark at Bold (뼬 률);
what the evenness check still finds (below). Then a designer's look, as the study says.

The file is about 4.2 to 4.7 MB a weight (NanumGothic Regular: 4.7 MB). Since 0.6 it keeps
each point as a step from the last, a byte where it fits, with flags repeated; leaves out
the on-curve points midway between two off-curve ones (TrueType puts them back); and draws
each circle in as few curves as keep it within half a unit of the true one. Before, about
13 MB. Drawn at 64 px, every character of 0.6 is as 0.5's: no advance changed, the pixels
a fifth of a level apart on average, the worst one 42 levels of 255.

The name is a working one; on 2026-12-25 no font of that name was found (there are display
fonts called "Hangul" and "Hangeul"). Under the SIL Open Font License 1.1, as the name table
says.

## Its own work

Every form here was written as lines and arcs on a 100-unit grid in `hangul.txt` and
`latin.txt`; no other font's outlines, points or files were read to make it. The one
number taken from another font is where the Latin capitals' middle sits (DejaVu's 729 / 2),
for lining Hangul up with Latin text. A comparison of the shapes, 2026-12-25 (each
character cut to its box, scaled to 48 by 48, blurred, correlated; 1 is the same shape):

| | median | most alike |
|---|---|---|
| X Hangul 400 and NanumGothic, the 11,172 syllables | 0.631 | 0.961 (뾰) |
| NanumGothic Regular and its Bold: one design, two weights | 0.916 | 0.984 |
| X Hangul 400 and DejaVu Sans, Latin | 0.882 | 0.993 (T) |
| NanumGothic and DejaVu Sans, Latin: two designs | 0.930 | 0.992 |

The Hangul is far from Nanum (the one Korean font here), much further than Nanum's own two
weights from each other; a few plain syllables of straight lines come out close in any two
gothics. Latin letters are close in any two sans fonts at this measure, so for them the
evidence is how they were made, above.


## How even the syllables are

`hangul_check font.ttf [sheet.png]` draws each of the 11,172 at 64 pixels by FreeType and
measures its ink, its box and its middle against the median; it prints each group's (the
vowel beside, below or both; a final or none) and the worst syllables of each kind, with how
far off they are, and draws them on a sheet beside a syllable of median measure. A group off
is the rules' to fix (the boxes in `syllable()`), a syllable a form's (`hangul.txt`).

The checks, 0.3 to 0.5 (the worst syllable of each kind, how far from the median, Regular):

| | 0.3 | 0.5 | what changed |
|---|---|---|---|
| darkest (뼬 퉬) | 0.090 | 0.055 | lines thinner the more of them a syllable has, thicker the fewer |
| lightest (그 니) | 0.119 | 0.098 | (the same; at most 12% thinner, 16% thicker) |
| sits lowest (늘 노) | 0.111 | 0.105 | ㄹ's finals and ㅌ shorter; ㄴ and ㅅ shorter above a vowel below |
| sits highest (룩 툭) | 0.100 | 0.102 | |
| smallest (그 브) | 0.094 | 0.047 | the initial larger and the vowel lower with no final; ㅡ ㅗ ㅛ's bar lower |
| leans (게 괘) | 0.106 | 0.094 | two-stemmed vowels' syllables a wider column, further left |

The group with the vowel below and no final went from a fifth shorter than the rest to a
twentieth. What's left is near what rules can do: two stems on the right will lean, an open
syllable has little ink; a designer's forms would take them further.
