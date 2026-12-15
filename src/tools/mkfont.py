"""Erzeugt aus einer TrueType-Schrift eine kantengeglaettete Bitmap-Schrift
als C-Modul (src/fw/font_aa.c / .h).

    python src/tools/mkfont.py

Warum ueberhaupt: die Anzeige hat bisher nur die 8x8-Blockschrift, die beim
Hochskalieren treppig wird.  Eine runde Schrift braucht weiche Kanten, sonst
sehen die Rundungen schlimmer aus als Ecken.  Also wird hier mit vier Bit
Deckung je Punkt gerastert; die Anzeige mischt beim Zeichnen zwischen Vorder-
und Hintergrundfarbe.  Das geht, weil lcd_text den Hintergrund seines
Zeichenkastens ohnehin selbst malt -- es gibt also immer eine bekannte Farbe
zum Mischen.

Vier Schnitte, alle aus Noto Sans Bold (SIL OFL, siehe unten):
  gross  nur Ziffern, Minus, Punkt, Leerzeichen -- dick und
         rund, auf einen Blick lesbar.  Die Einheit wird mit der kleinen
         Schrift daneben gesetzt; das haelt die Zellhoehe niedrig (sonst
         zwingt die Unterlaenge des g sie von 42 auf 73 Punkte) und sieht
         besser aus.
  klein  der druckbare ASCII-Bereich, fuer Menue und Werte
  mini   dasselbe kleiner, fuer Nebenzeilen (Verlauf, Status)
  titel  mittlere Groesse, Grossbuchstaben und
         Ziffern -- fuer Start- und Abschaltbild
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

# Eine FREIE Schrift, mit Absicht.
#
# Hier stand lange Segoe UI (seguibl/seguisb aus C:/Windows/Fonts).  Das
# sah gut aus und ging trotzdem nicht: Segoe gehoert Microsoft und ist
# mit Windows lizenziert, nicht zur Weitergabe -- auch nicht als
# gerasterte Bitmaps in einer fremden Firmware.  Diese Firmware wird
# aber weitergegeben, und zwar unter der GPL, die verlangt, dass das
# ganze Werk weitergegeben werden DARF.
#
# Noto Sans ist SIL OFL 1.1 und darf das.  Unter Windows liegt sie als
# NotoSansJP bei; deren Lateinteil ist dieselbe Zeichnung.  Wer die
# Datei nicht hat, holt sie bei https://fonts.google.com/noto und setzt
# FONT_DIR auf den Ordner.
#
# Die Groessen sind NICHT frei gewaehlt.  Sie sind die groessten, bei
# denen keine Zeichenkette der Oberflaeche breiter und keine Zelle
# hoeher wird als mit der alten Schrift -- damit kann keine
# Platzbedingung brechen, die vorher gehalten hat.  Nachgerechnet mit
# .scratch/schriftprobe.py gegen alle Texte beider Sprachen.
FONTS = os.environ.get("FONT_DIR", "C:/Windows/Fonts/")
FETT = "NotoSansJP-Bold.ttf"
GROSS = (FETT, 70, "0123456789-. ")
KLEIN = (FETT, 11, "".join(chr(c) for c in range(32, 127)))
MINI = (FETT, 7, KLEIN[2])
TITEL = (FETT, 30,
         "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 .-")


def rastere(datei, hoehe, zeichen):
    """Rastert zeichen -- und FUELLT DIE LUECKEN.

    Der Zeichner in lcd.c findet ein Zeichen ueber seinen Abstand zum
    ersten im Satz.  Ein Satz wie "0123456789-. " ist aber nicht
    zusammenhaengend: Minus ist 45, Punkt 46, die Ziffern 48 bis 57.
    Wer so indiziert, greift daneben -- das Minus fiel lautlos aus, und
    negative Gewichte standen ohne Vorzeichen da.

    Also wird immer der ganze Bereich vom kleinsten bis zum groessten
    verlangten Zeichen erzeugt; was niemand bestellt hat, kommt als
    leerer Eintrag hinein und kostet nur die Tabellenzeile.
    """
    pfad = FONTS + datei
    if not os.path.exists(pfad):
        return None
    ft = ImageFont.truetype(pfad, hoehe)
    lo = min(ord(c) for c in zeichen)
    hi = max(ord(c) for c in zeichen)
    gewollt = set(zeichen)
    zeichen = "".join(chr(c) for c in range(lo, hi + 1))
    # gemeinsame Grundlinie und Zellhoehe ueber alle Zeichen
    auf, ab = 0, 0
    erst = True
    for z in zeichen:
        b = ft.getbbox(z)
        if z not in gewollt:
            continue                 # Fuellzeichen bestimmen die Hoehe nicht
        if not b or b[2] <= b[0] or b[3] <= b[1]:
            continue                 # leere Zeichen zaehlen nicht mit --
        if erst:                     # sonst zieht das Leerzeichen die
            auf, ab = b[1], b[3]     # Oberkante auf null und die Zelle
            erst = False             # wird viel zu hoch
        auf = min(auf, b[1])
        ab = max(ab, b[3])
    zell = ab - auf
    glyphen = []
    for z in zeichen:
        b = ft.getbbox(z)
        vor = int(round(ft.getlength(z)))
        if z not in gewollt:
            glyphen.append((z, 0, 0, 0, 0, b""))   # Luecke: leerer Eintrag
            continue
        if not b or b[2] <= b[0] or b[3] <= b[1]:
            glyphen.append((z, vor, 0, 0, 0, b"" ))
            continue
        br = b[2] - b[0]
        img = Image.new("L", (br + 2, zell + 2), 0)
        ImageDraw.Draw(img).text((-b[0] + 1, -auf + 1), z, font=ft, fill=255)
        px = img.load()
        daten = bytearray()
        for sx in range(img.width):            # spaltenweise, wie das Panel
            for sy in range(0, img.height, 2):
                a = px[sx, sy] >> 4
                b2 = px[sx, sy + 1] >> 4 if sy + 1 < img.height else 0
                daten.append((a << 4) | b2)
        glyphen.append((z, vor, img.width, img.height, b[0] - 1, bytes(daten)))
    return zell + 2, glyphen


def schreibe(f, name, zell, glyphen):
    blob = bytearray()
    eintraege = []
    for z, vor, br, ho, links, daten in glyphen:
        eintraege.append((z, vor, br, ho, links, len(blob)))
        blob += daten
    f.write("/* %s: Zellhoehe %d, %d Zeichen, %d Bytes */\n"
            % (name, zell, len(glyphen), len(blob)))
    f.write("static const uint8_t %s_px[%d] = {\n" % (name, len(blob)))
    for i in range(0, len(blob), 16):
        f.write("    " + "".join("0x%02X," % b for b in blob[i:i + 16]) + "\n")
    f.write("};\n")
    f.write("static const struct aaglyph %s_gl[%d] = {\n" % (name, len(eintraege)))
    for z, vor, br, ho, links, off in eintraege:
        f.write("    { %4d, %3d, %3d, %4d, %6d },   /* %s */\n"
                % (off, br, ho, links, vor, repr(z)))
    f.write("};\n")
    f.write("const struct aafont font_%s = { %s_px, %s_gl, %d, %d, %d, %d };\n\n"
            % (name, name, name, ord(glyphen[0][0]), len(glyphen), zell,
               max(g[3] for g in glyphen)))


def main():
    teile = []
    for name, (datei, hoehe, zeichen) in (
            ("gross", GROSS), ("klein", KLEIN),
            ("mini", MINI), ("titel", TITEL)):
        r = rastere(datei, hoehe, zeichen)
        if r is None:
            # Kein Ausweichen auf irgendeine vorhandene Schrift: eine
            # andere Zeichnung hat andere Breiten, und dann gilt die
            # Platzgarantie oben nicht mehr.
            print("FEHLER: %s nicht in %s gefunden." % (datei, FONTS))
            print("        Noto Sans holen (SIL OFL): "
                  "https://fonts.google.com/noto")
            print("        und FONT_DIR auf den Ordner setzen.")
            return 1
        teile.append((name, r[0], r[1]))
        print("  %-6s %-14s Zellhoehe %2d  %d Zeichen"
              % (name, datei, r[0], len(r[1])))

    with open("src/fw/font_aa.c", "w", newline="\n") as f:
        f.write('/* Kantengeglaettete Schriften -- erzeugt von '
                'src/tools/mkfont.py, nicht von Hand aendern. */\n'
                '#include "font_aa.h"\n\n')
        for name, zell, glyphen in teile:
            schreibe(f, name, zell, glyphen)

    with open("src/fw/font_aa.h", "w", newline="\n") as f:
        f.write('''/* Kantengeglaettete Schriften: vier Bit Deckung je Punkt.
 *
 * Die Punkte liegen SPALTENWEISE, zwei je Byte (erst die obere Halbzeile,
 * dann die untere) -- genau in der Reihenfolge, in der lcd_text sie in das
 * Fenster schiebt, damit das Zeichnen ohne Umsortieren auskommt.
 */
#ifndef FONT_AA_H
#define FONT_AA_H
#include <stdint.h>

struct aaglyph {
    uint16_t off;        /* Beginn im Punktefeld */
    uint8_t  br;         /* Breite in Punkten */
    uint8_t  ho;         /* Hoehe in Punkten */
    int16_t  links;      /* Versatz von der Schreibmarke */
    int16_t  vor;        /* wie weit die Schreibmarke danach rueckt */
};

struct aafont {
    const uint8_t        *px;
    const struct aaglyph *gl;
    uint8_t  erstes;     /* ASCII des ersten Zeichens */
    uint8_t  anzahl;
    uint8_t  zelle;      /* Hoehe der Zelle */
    uint8_t  maxho;
};

extern const struct aafont font_gross;   /* Gewichtszahl */
extern const struct aafont font_klein;   /* Menue und Werte */
extern const struct aafont font_mini;    /* Nebenzeilen */
extern const struct aafont font_titel;   /* Start- und Abschaltbild */

/* Zeichnet s bei (x, y).  Mischt gegen bg, malt den Zeichenkasten also
 * selbst aus -- wie lcd_text.  Gibt das x hinter dem letzten Zeichen. */
int lcd_text_aa(int x, int y, const char *s, uint16_t fg, uint16_t bg,
                const struct aafont *f);
/* Breite, die s belegen wuerde -- fuer Rechtsbuendigkeit und Zentrierung. */
int lcd_text_aa_w(const char *s, const struct aafont *f);

#endif
''')
    print("  geschrieben: src/fw/font_aa.c (%d Bytes)"
          % os.path.getsize("src/fw/font_aa.c"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
