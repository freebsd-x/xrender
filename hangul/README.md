# X Hangul

Our own Korean font, with its own English letters, drawn here (manifest `OWN-FONTS.md`,
steps 2 and 3), and X Hangul Mono for a terminal (below). `latin.txt` draws a–z, A–Z, 0–9 and the common signs in the same lines,
proportionally spaced, the figures all one width for columns. `hangul.txt` draws
each jamo as lines on a 100 x 100 box, with a form for each place it can be in (beside a
vertical vowel, above a horizontal one, in a mixed one, as a final, alone); `hangul_font`
places them by rule into all 11,172 modern syllables and writes a TrueType font, at a
weight (300, 400, 600, 700: the icons' four), with no outside tools:

    ninja -C out sdk/xrender/hangul_font
    out/sdk/xrender/hangul_font sdk/xrender/hangul/hangul.txt /tmp/x-hangul-400.ttf --weight=400
    out/sdk/xrender/font_sheet /tmp/sheet.png --name "X Hangul" \
        --regular /usr/local/share/fonts/dejavu/DejaVuSans.ttf,/tmp/x-hangul-400.ttf

Version 0.7 (2026-12-25; that day 0.1 without Latin, 0.2 without kerning, 0.3 and 0.4
before and after the first evenness check, 0.5 three times the size, 0.6 before the work on
small text): monoline, round ends, as the icons; every syllable from the rules and the place
forms, none corrected by hand yet. Installed with the desktop (`share/freebsdx/x-hangul`) and
used for Korean text when it's chosen in Settings > Appearance. It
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

## Small text

Most of the desktop's text is 11 to 15 px, drawn from each glyph made once at 48 px into a
distance field and shrunk (`font_atlas.cc`, `ui_text.frag`): no hinting, so what counts is
how much white a syllable has room for. Measured on all 11,172 at 13 px, the white between
lines narrower than a pixel (it fills in), against the ink: 0.098 in 0.6, NanumGothic 0.053.
Where it was: syllables a tenth smaller than Nanum's with wider gaps between them, and a few
letters in the short places (a final, over a horizontal or a mixed vowel). In 0.7:

- the syllable's square 900 by 940 in an advance of 940 (was 860 by 890 in 920): as big as
  Korean text beside Latin looks the same size;
- ㄹ in the short places with its middle aslant, so each of its two spaces opens wide where it
  opens; ㅌ's middle bar short there, and a final ㅌ 10% taller (the vowel above moved up
  whole); a final ㅂ's bar higher; ㅔ and ㅖ's two stems further apart;
- the signs of Korean text (※ 「 」 、 。) a syllable wide whatever latin.txt draws them on.

The narrow white went from 0.098 to 0.076 (ㅔ ㅖ 0.18 to 0.06, a final ㅂ 0.15 to 0.04, a final
ㅌ 0.18 to 0.09, ㄹ 0.19 to 0.12). Making every crowded final taller did a little more for the
white but moved the proportions towards Nanum's (likeness 0.669), so the place forms do it
instead. The evenness check is about where it was. Still to do: ㅋ as a final and the
compounds of ㄹ, and a horizontal bar between two rows of pixels coming out as a grey band.

## X Hangul Mono

The same Hangul and Latin for a terminal and code: `hangul_font … --mono` makes X Hangul
Mono, every Latin letter, figure and sign one cell of 500 and every syllable (and 「 」 、 。)
two, 1000, the syllable's square as X Hangul's in the middle; marked fixed-pitch, no
kerning. Latin letters wider than a cell are narrowed in their points, not their lines, so
they keep their width; narrower ones sit in the middle. `latin-mono.txt` has its own forms
of the ones a cell needs another way, read before latin.txt: i l I 1 told apart at a glance
(arms and feet; r and f none, with one r read as I in "rm -rf"), 0 marked inside, never an O,
m's stems near the cell's edges, @ and % drawn for a cell, and bigger dots for . , : ;.
Its Latin lines are 15% heavier than X Hangul's (80 units at Regular, 120 at Bold; DejaVu
Sans Mono's 90 and 142); the Hangul keeps its weight.

At 13 px its Latin has about as little white filling in as DejaVu Sans Mono's (Regular
0.016 against 0.013, Bold 0.012 against 0.013; @ the worst, 0.13). Its Latin and DejaVu
Sans Mono's come out 0.889 alike by the measure below, as any two sans fonts' do.

## X Hangul Round

`hangul_font … --round`: the same letters from the same two files, softer. Where a line
turns a corner it bends instead, from 150 units before to 150 after (a sharper corner from
nearer, so V, M and Z keep their points; never past 45% of a side), and its lines are 12%
heavier. 5.0 MB at Regular, 5.5 at Bold.

Against two round Korean fonts by others, 2026-12-25, on the 2,357 syllables all have (by a
coarser measure than the one below, so not to be compared with its numbers):

| | median | most alike |
|---|---|---|
| X Hangul Round 400 and Jua | 0.668 | 0.921 (삿) |
| X Hangul Round 700 and Jua | 0.684 | 0.951 (됴) |
| X Hangul Round 400 and Nanum Square Round Regular | 0.608 | 0.975 (뜨) |
| X Hangul Round 700 and Nanum Square Round Bold | 0.592 | 0.908 (또) |
| Jua and Nanum Square Round: two designs by others | 0.693 | 0.905 (눕) |
| NanumGothic and Nanum Square Round | 0.924 | 0.994 (귿) |
| Nanum Square Round Regular and its Bold: one design | 0.960 | 0.991 |

It is further from each than they are from each other; the most alike are plain syllables of
straight lines. The fonts were only measured, after the letters were drawn.

## X Hangul Serif

`hangul_font … --serif`: the same letters from the same two files, drawn with a broad pen
instead of a round one: uprights thick, level lines thin. In Hangul an upright has a beak at
its top, a level line a rise at its right end, and slanting lines thin towards their feet;
in Latin the stems have feet, and the letters more room at their sides for them. In a crowded
jamo (ㅃ, ㅍ, ㅆ) the pen is smaller, worked out together with the lines' places in its box,
so its white stays open; a syllable's lines are thinner the more ink they'd have, an upright
counting for more than a level line. 3.6 MB at Regular, 3.5 at Bold.

By hangul_check its darkest syllable is 0.083 from the median at Regular (뺴) and 0.090 at Bold
(뼤) (X Hangul's 0.055), its lightest (그) 0.103 and 0.108 (X Hangul's 0.103).

A level line is never thinner than 49 units, whatever the weight and however full the syllable
(kLevel): 0.64 of a pixel at 13 px. Before, Regular's were 41 units, and 33 in a syllable full
of lines: half a pixel or less at 13 px, where they came out grey, 295 syllables' under half
a pixel. Now none is, at 13 px or at 12 (the syllables' median 0.62 of a pixel at 13 px, from
0.50; X Hangul's is 0.88). A crowded jamo's pen is at least 0.8 of the syllable's in height
(0.7 before). Bold's lines were thick enough and are nearly as they were. It reads from 13 px;
X Hangul is still the clearer below 15.

Against two serif Korean fonts by others, 2026-12-25, on all 11,172 syllables (the coarser
measure of X Hangul Round's table):

| | median | most alike |
|---|---|---|
| X Hangul Serif 400 and Nanum Myeongjo Regular | 0.361 | 0.868 (벅) |
| X Hangul Serif 700 and Nanum Myeongjo Bold | 0.411 | 0.911 (빅) |
| X Hangul Serif 400 and Noto Serif KR 400 | 0.383 | 0.885 (벅) |
| X Hangul Serif 700 and Noto Serif KR 700 | 0.457 | 0.927 (푯) |
| Nanum Myeongjo and Noto Serif KR: two designs by others | 0.890 | 0.993 (기) |
| Nanum Myeongjo Regular and its Bold: one design | 0.958 | 0.993 |
| X Hangul Serif and X Hangul | 0.916 | 0.982 |

It is far from both, much further than they are from each other: its syllables have X Hangul's
build, not a myeongjo's. The fonts were only measured, after the letters were drawn. (With the level
lines' least width, 2026-12-26: 0.364 and 0.410 against Nanum Myeongjo, as far as before.)

## Its own work

Every form here was written as lines and arcs on a 100-unit grid in `hangul.txt` and
`latin.txt`; no other font's outlines, points or files were read to make it. The one
number taken from another font is where the Latin capitals' middle sits (DejaVu's 729 / 2),
for lining Hangul up with Latin text. A comparison of the shapes, 2026-12-25 (each
character cut to its box, scaled to 48 by 48, blurred, correlated; 1 is the same shape):

| | median | most alike |
|---|---|---|
| X Hangul 0.7, 400, and NanumGothic, the 11,172 syllables | 0.642 | 0.965 |
| X Hangul 0.7, 400, and Noto Sans KR | 0.650 | 0.976 (백) |
| X Hangul 0.6 and NanumGothic / Noto Sans KR | 0.631 / 0.639 | 0.961 / 0.979 |
| Noto Sans KR and NanumGothic: two designs by others | 0.898 | 0.989 |
| NanumGothic Regular and its Bold: one design, two weights | 0.916 | 0.984 |
| X Hangul 400 and DejaVu Sans, Latin | 0.882 | 0.993 (T) |
| NanumGothic and DejaVu Sans, Latin: two designs | 0.930 | 0.992 |

The Hangul is far from both, much further than they are from each other, or Nanum's own two
weights; each change of 0.7 was measured against Nanum as it was made, and one that moved it
closer was left out (above); a few plain syllables of straight lines come out close in any two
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
