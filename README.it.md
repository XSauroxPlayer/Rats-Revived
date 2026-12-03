# Rats! Revived

*[English](README.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

**Rats!** 3.0 (Sean O'Connor, Windows Games UK, 1994-2004) su Windows 10 e 11: senza installazione, scalato con
pixel netti alle risoluzioni moderne, con tutto il labirinto sullo schermo, schermo intero e la guida originale.

![Rats! su Windows 11](docs/screenshot.png)

## Giocare

1. Scarica `Rats-Revived.zip` dalle [release](../../releases) e scompattalo dove vuoi.
2. Avvia `Rats.exe`.

Uccidi tutti i topi prima che si accoppino e invadano il labirinto: prendi un oggetto a destra e posalo nel
labirinto. P mette in pausa, Q attiva o disattiva i suoni, Esc termina la partita. Alt+Invio o F11 passano da
finestra a schermo intero e viceversa.

## Cosa sistema

Il `Rats.exe` originale, non modificato, carica dalla sua cartella il nostro `winmm.dll`, che:

- dà al gioco una finestra virtuale e la mostra scalata con Direct3D 11 (pixel netti a qualsiasi grandezza), in
  una finestra ridimensionabile o a schermo intero, rimappando il mouse; c'è anche una via di riserva con GDI;
- fa mostrare al campo di gioco tutto il labirinto di 32 x 32 caselle invece di una parte di 23 x 19 da far
  scorrere (il gioco calcola l'area visibile dalla grandezza della finestra; `View=classic` torna all'originale);
- evita che il gioco tenga un core della CPU al 100 %;
- tiene `RATS.INI` e i record nella cartella del gioco (altrimenti Windows mette le impostazioni in AppData);
- apre la guida originale, convertita da WinHelp (che Windows 10 e 11 non hanno più) in pagine HTML;
- disegna i topi su tutto il labirinto (l'originale salta quelli fuori dalla sua piccola vista);
- fa sovrapporre gli effetti sonori (XAudio2) invece di farli interrompere a vicenda;
- ingrandisce i puntatori del mouse del gioco insieme all'immagine.

## Impostazioni

`RATS.INI`, sezione `[Display]`:

| Chiave | Valori |
| --- | --- |
| `Mode` | `window` (predefinito), `fullscreen` |
| `Scale` | grandezza della finestra in multipli dell'immagine; `0` (predefinito) = la più grande possibile |
| `Filter` | `sharp` (predefinito), `nearest`, `smooth` |
| `Fit` | `aspect` (predefinito), `integer`, `stretch` |
| `View` | `full` (predefinito, 32 x 32 caselle), `classic` (23 x 19), oppure ad es. `28x24` |
| `Renderer` | `d3d11` (predefinito), `gdi` |
| `Cursor` | `scaled` (predefinito), `original` |

Sezione `[Sound]`: `Mix=1` (predefinito) fa sovrapporre gli effetti, `Mix=0` li suona uno alla volta come l'originale.

Se qualcosa non va, `rats_log.txt` nella cartella del gioco dice cosa è successo.

## Compilare

Servono Visual Studio 2022 (C++), Python 3, 7-Zip, [innoextract](https://constexpr.org/innoextract/) e
l'installer originale `Rats! 3.0 Setup FULL PC-game.exe` (Inno Setup, mai eseguito: viene solo scompattato).

```
build.bat                                   :: wrapper\build\Release\winmm.dll
python tools\build.py --out game            :: cartella del gioco dall'installer
powershell -File tools\make_dist.ps1        :: dist\Rats-Revived.zip
```

`tools/hlp2html.py` è un piccolo convertitore da WinHelp 3.1 a HTML; `tools/gen_winmm_proxy.py` genera i rimandi
che passano le altre funzioni di winmm alla DLL di sistema. `NOTES.md` contiene l'analisi (Ghidra) e i dettagli.

## Test

`tools/run_test.ps1` avvia il gioco, invia comandi di menu e clic in coordinate del gioco (il mouse vero non
viene toccato), cattura le sue finestre con PrintWindow e stampa il log di debug:

```
powershell -File tools\run_test.ps1 -Seconds 12 -Shots "5 9" -Actions "2:dlg 1;3:menu 210;5:vclick 704 180"
```

## Licenza

Il codice di questo repository è sotto licenza MIT (vedi `LICENSE`).
Rats! e i suoi dati appartengono ai rispettivi titolari dei diritti.

## Supporto

Questo progetto è gratuito. Se ti è utile, puoi [offrirmi un caffè su Ko-fi](https://ko-fi.com/xsauroxplayer).
