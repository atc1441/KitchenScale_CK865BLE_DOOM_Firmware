/* Kantengeglaettete Schriften: vier Bit Deckung je Punkt.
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
