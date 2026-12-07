/* Translations of the remaster's own interface: the F1 menu, its messages and
 * the move panels. The language is the one chosen for the game texts
 * (System > Language, cfg.lang), so menu, panels and game speak the same one.
 *
 * ui_tr(english) returns the string in the current language, or the English
 * one when there is no translation. The table is keyed by the English text;
 * formats (%d, %s) must keep the same conversions in the same order.
 * To add a language: a new column here (UI_LANGS) and a choice in menu.c. */
#include "settings.h"
#include <string.h>

#define UI_LANGS 2    /* 0 English, 1 Italiano (French, Spanish, Portuguese: to do) */

static const char *const tr[][UI_LANGS] = {
    /* tabs, title, help */
    { "Controls", "Comandi" }, { "Cheats", "Trucchi" }, { "System", "Sistema" },
    { "Tab: section      Up/Down: select      Left/Right: change      Enter: confirm      F1/Esc: close",
      "Tab: sezione      Su/Gi\xc3\xb9: scegli      Sinistra/Destra: cambia      Invio: conferma      F1/Esc: chiudi" },
    /* common values */
    { "Off", "No" }, { "On", "S\xc3\xac" }, { "Player 1", "Giocatore 1" }, { "Player 2", "Giocatore 2" }, { "Both", "Entrambi" },
    /* Video */
    { "Display", "Schermo" }, { "Mode", "Modalit\xc3\xa0" }, { "Window", "Finestra" }, { "Fullscreen", "Schermo intero" },
    { "Aspect ratio", "Proporzioni" }, { "4:3 integer", "4:3 intero" }, { "Stretch", "Allungato" },
    { "Widescreen (experimental)", "Widescreen (sperimentale)" }, { "Off (4:3)", "No (4:3)" }, { "Fit the window", "Adatta alla finestra" },
    { "Filter", "Filtro" }, { "Sharp", "Nitido" }, { "Smooth", "Morbido" },
    { "Scanline strength", "Intensit\xc3\xa0 scanline" }, { "Curvature", "Curvatura" }, { "Phosphor mask", "Maschera dei fosfori" },
    { "Glow", "Bagliore" }, { "Vignette", "Vignettatura" },
    /* Remaster */
    { "Artwork and move panels (sides of a wide screen)", "Cornice e pannelli delle mosse (ai lati dello schermo largo)" },
    { "Artwork (artwork folder)", "Cornice (cartella artwork)" }, { "Move panels", "Pannelli delle mosse" },
    { "Graphics", "Grafica" }, { "Picture (F2)", "Immagine (F2)" }, { "Remastered", "Rimasterizzata" }, { "Classic (1996)", "Classica (1996)" },
    { "Pixel art smoothing (2xBR)", "Ammorbidimento pixel art (2xBR)" },
    { "Diagnostics", "Diagnostica" }, { "Sprite boxes (F4)", "Riquadri degli sprite (F4)" },
    /* Controls */
    { "Gamepads", "Pad" }, { "First pad plays", "Il primo pad comanda" }, { "Second pad plays", "Il secondo pad comanda" },
    { "One-button moves", "Mosse con un tasto" }, { "Vibration when hit", "Vibrazione quando vieni colpito" },
    { "Special 1", "Speciale 1" }, { "Special 2", "Speciale 2" }, { "Special 3", "Speciale 3" },
    { "Special 4", "Speciale 4" }, { "Special 5", "Speciale 5" }, { "Special 6", "Speciale 6" },
    { "Killer chain: 20 hits", "Killer chain: 20 colpi" }, { "Killer chain: 40 hits", "Killer chain: 40 colpi" },
    { "Deadly move", "Mossa mortale" }, { "Idiot move", "Mossa idiota" },
    { "%d pad(s).  %s.  B/F = back/forward, SP HP SK HK = X Y A B", "Pad: %d.  %s.  B/F = indietro/avanti, SP HP SK HK = X Y A B" },
    { "%d pad(s) connected.  The moves of your fighter show here during a fight",
      "Pad collegati: %d.  Durante un incontro qui compaiono le mosse del tuo lottatore" },
    { "%s: %d specials", "%s: %d speciali" }, { ", killer chain", ", killer chain" }, { ", combo breaker", ", combo breaker" },
    { ", deadly move", ", mossa mortale" }, { ", idiot move", ", mossa idiota" },
    /* Audio */
    { "Music (CD)", "Musica (CD)" }, { "Sound effects", "Effetti sonori" },
    /* Cheats */
    { "The game's own cheats (credits codes, some never documented)", "I trucchi del gioco (codici dei crediti, alcuni mai documentati)" },
    { "Infinite health (MENACHENONMIDOLE, VOLEMOSEBBENE)", "Vita infinita (MENACHENONMIDOLE, VOLEMOSEBBENE)" },
    { "Infinite continues (ETERNALCOINS)", "Continue infiniti (ETERNALCOINS)" },
    { "Game speed", "Velocit\xc3\xa0 di gioco" }, { "Normal", "Normale" },
    { "Faster (SENDMEFASTER)", "Pi\xc3\xb9 veloce (SENDMEFASTER)" }, { "Underwater (BLOOBABLOOBA)", "Sott'acqua (BLOOBABLOOBA)" },
    { "Handheld console mode (NEEDNOBATTERIES)", "Console portatile (NEEDNOBATTERIES)" },
    { "Toon sounds (TOONSOUND)", "Suoni da cartone animato (TOONSOUND)" },
    { "Pong in the pause, P key (YEOLDEGAME)", "Pong nella pausa, tasto P (YEOLDEGAME)" },
    { "Unlock Pain and Death (GREATWHITEGUY, WIZARDRULES)", "Sblocca Pain e Death (GREATWHITEGUY, WIZARDRULES)" },
    { "Stop the clock", "Ferma il tempo" }, { "Knock-out at the first hit", "KO al primo colpo" },
    { "Player 1's hits", "Colpi del giocatore 1" }, { "Everyone's hits", "Colpi di tutti" },
    { "Pain and Death are now in the select screen (saved by the game in PRAY.DEF)",
      "Pain e Death sono ora nella schermata di selezione (salvati dal gioco in PRAY.DEF)" },
    { "Pain and Death unlocked for this session (PRAY.DEF not found: start a game once first)",
      "Pain e Death sbloccati per questa sessione (PRAY.DEF non trovato: avvia prima una partita)" },
    /* System */
    { "Language", "Lingua" }, { "Game texts (taunts, cards, endings)", "Testi del gioco (provocazioni, schede, finali)" },
    { "Official 1.1 patch texts (patch folder)", "Testi della patch ufficiale 1.1 (cartella patch)" },
    { "General", "Generale" }, { "Restore defaults", "Ripristina le impostazioni predefinite" },
    { "Restart the game", "Riavvia il gioco" }, { "Quit the game", "Esci dal gioco" },
    { "Defaults restored", "Impostazioni predefinite ripristinate" }, { "Press Enter again to quit", "Premi di nuovo Invio per uscire" },
    { "1.1 patch found: %d corrected text files (English) used instead of the 1.0 ones",
      "Patch 1.1 trovata: %d file di testo corretti (in inglese) usati al posto di quelli della 1.0" },
    { "Put the official patch P4DEATH1.ZIP (or its files) in a folder named patch next to the game",
      "Metti la patch ufficiale P4DEATH1.ZIP (o i suoi file) in una cartella chiamata patch accanto al gioco" },
    { "Export the game texts to lang/en.txt (to translate)", "Esporta i testi del gioco in lang/en.txt (da tradurre)" },
    { "%d texts written to lang/en.txt in the game folder", "%d testi scritti in lang/en.txt nella cartella del gioco" },
    { "Could not write lang/en.txt (no .INS files in the game folder?)", "Impossibile scrivere lang/en.txt (nessun file .INS nella cartella del gioco?)" },
    { "Italiano: %d texts from lang/it.txt (shown the next time the game loads them)",
      "Italiano: %d testi da lang/it.txt (compaiono la prossima volta che il gioco li carica)" },
    { "Italiano: lang/it.txt not found next to PRAY.EXE: texts stay in English",
      "Italiano: lang/it.txt non trovato accanto a PRAY.EXE: i testi restano in inglese" },
    /* move panels */
    { "SPECIAL MOVES", "MOSSE SPECIALI" }, { "Special move", "Mossa speciale" },
    { "Opening", "Apertura" }, { "then, 20 hits", "poi, 20 colpi" }, { "or 40 hits", "oppure 40 colpi" },
    { "DEADLY MOVE", "MOSSA MORTALE" }, { "IDIOT MOVE", "MOSSA IDIOTA" },
    { "P1 P2 punch, K1 K2 kick (fast, strong): pad X Y, A B", "P1 P2 pugno, K1 K2 calcio (veloce, forte): pad X Y, A B" },
    { "Arrows as facing right", "Frecce: rivolto a destra" },
    { "Deadly and idiot move: match won, at the right distance", "Mosse mortale e idiota: a incontro vinto, alla distanza giusta" },
};

int ui_lang(void) { return cfg.lang >= 0 && cfg.lang < UI_LANGS ? cfg.lang : 0; }

const char *ui_tr(const char *en)
{
    int l = ui_lang();
    if (!l || !en) return en;
    for (size_t i = 0; i < sizeof tr / sizeof *tr; i++)
        if (!strcmp(tr[i][0], en)) return tr[i][l] ? tr[i][l] : en;
    return en;
}
