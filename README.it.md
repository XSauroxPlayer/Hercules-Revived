# Hercules Revived

*[Read in English](README.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![Il campo di addestramento, in finestra a 1280x960](docs/screenshot.png)

**Disney's Hercules Action Game** (Disney Interactive / Eurocom, 1997) su Windows 10 e 11, in italiano o in inglese.
Il gioco era fatto per Windows 95 con DirectDraw a 320x240 in 256 colori, con filmati e musica letti dal CD. Questo
progetto gli dà un nuovo `ddraw.dll`, messo accanto a `HERCULES.EXE` non modificato: mostra il gioco ingrandito sul
monitor con Direct3D 11, suona la musica del CD da un file e fa partire il gioco dalla sua cartella, senza disco,
senza installazione e senza registro di sistema.

## Giocare

1. Scarica `Hercules-Revived.zip` dalla pagina [Releases](../../releases) ed estrailo.
2. Avvia `Hercules\Hercules.exe` e scegli la lingua (Italiano o English).

Non serve installare nulla, montare immagini o avere il CD, e niente viene scritto fuori dalla cartella del gioco: le
impostazioni che il gioco teneva nel registro sono in `HerculesRevived.ini`. Prima partono i filmati Disney ed Eurocom
(Esc li salta), poi il gioco va a schermo intero, ingrandito sul monitor con le sue proporzioni 4:3. Alt+Invio passa
alla finestra e viceversa.

Tasti predefiniti (si cambiano in F2 > Tastiera):

| Tasto | Azione |
| --- | --- |
| Frecce | movimento |
| Z | salto |
| X | spada |
| C | pugno |
| D | superpugno |
| S | cambia arma |
| Esc | pausa |
| F2 | opzioni: tastiera, pulsantiera, suono, difficoltà |
| F3 | riavvia il livello (nella schermata del titolo: carica gioco) |
| Alt+Invio | schermo intero / finestra |
| F1 | guida |

Il gioco accetta anche un joystick o un gamepad (F2 > Pulsantiera).

## Cosa sistema

- **Grafica.** L'immagine 320x240 del gioco è ingrandita dalla scheda video su tutto il monitor (o sulla finestra),
  con pixel quadrati nitidi e bordi smussati (`filter=sharp`), oppure bilineare, oppure a pixel semplici. Lo schermo
  intero è una finestra senza bordi: nessun cambio di risoluzione, Alt+Tab immediato.
- **Finestra.** La finestra parte grande quanto lo schermo permette (un multiplo intero di 320x240) e si può
  ridimensionare o ingrandire; le dimensioni del menu del gioco funzionano ancora.
- **Il CD.** Il gioco legge i filmati dalla sua cartella e non chiede più il disco. La traccia audio del CD (tutta la
  colonna sonora) è convertita in un file Ogg Vorbis e suonata come farebbe il CD.
- **Registro.** Il gioco voleva una chiave di installazione nel registro di Windows e ci salvava le impostazioni: ora
  stanno entrambe in `HerculesRevived.ini`. Niente installazione, niente `C:\Windows\DISNEY.INI`.
- **Guida.** Windows 10 e 11 non aprono più il file di guida del gioco (.hlp): è convertito in pagine HTML, F1 le
  apre nel browser.
- **Tastiera.** I tasti premuti in altre finestre non muovono più Hercules.
- **Lingue.** I dischi italiano e inglese contengono versioni diverse del gioco: ci sono entrambe, il launcher avvia
  quella scelta.

## Impostazioni

`HerculesRevived.ini`, nella cartella `Hercules`:

| Sezione | Chiave | Valori (predefinito per primo) | Effetto |
| --- | --- | --- | --- |
| `[game]` | `language` | `it`, `en` | la lingua che avvia il launcher |
| `[launcher]` | `ask` | `1`, `0` | chiedere la lingua a ogni avvio |
| `[display]` | `mode` | `fullscreen`, `window` | come parte il gioco (Alt+Invio cambia) |
| `[display]` | `window_scale` | `0`, `1`..`n` | finestra all'avvio: 320x240 per n, 0 = la più grande possibile |
| `[display]` | `filter` | `sharp`, `smooth`, `nearest` | come viene ingrandita l'immagine |
| `[display]` | `integer_scale` | `0`, `1` | ingrandimento solo per multipli interi (bordi neri) |
| `[display]` | `renderer` | `gpu`, `gdi` | Direct3D 11, oppure GDI se la scheda video dà problemi |
| `[audio]` | `music_volume` | `100`, `0`..`100` | volume della musica (audio CD), percentuale |
| `[debug]` | `log` | `1`, `0`, `2` | `ddraw_log.txt` accanto al gioco: 0 niente, 1 problemi, 2 tutto |

Le impostazioni del gioco (tasti, volumi, difficoltà) sono salvate in `[registry.it]` / `[registry.en]` dello stesso
file.

## Compilare

Servono Python 3 (`capstone` e `pefile` solo per gli strumenti di analisi), ffmpeg, 7-Zip e Visual Studio 2022 con
C++. Le immagini dei dischi non sono in questo repository: metti `Disney_Hercules_Action_Game_ITA.bin/.cue` e/o
`HERCULES_ENG.bin/.cue` nella cartella del repository.

```
powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1
```

Esegue `build.bat` (la DLL e il launcher), `tools\build.py` (la cartella del gioco, letta direttamente dalle immagini:
l'archivio dell'installazione `DATA\DATA32.Z` estratto da `tools\isz.py`, i filmati, la guida in HTML, la traccia
audio come `music\track02.ogg`), poi scrive `dist\Hercules\` e `dist\Hercules-Revived.zip`. Per lo sviluppo,
`python tools\build.py` e `build.bat` creano il gioco in `game\`.

| Percorso | Contenuto |
| --- | --- |
| `wrapper\src\` | i sorgenti di `ddraw.dll` (C): `game.c` registro, unità CD, guida, `cdaudio.c` la musica del CD, `present.c` l'immagine (Direct3D 11), `ddraw.c` `surface.c` DirectDraw, `input.c` la tastiera |
| `launcher\` | `Hercules.exe`, la scelta della lingua |
| `wrapper\HerculesRevived.ini` | le impostazioni predefinite |
| `tools\` | `build.py`, `isz.py` (archivi InstallShield 3), `hlp2html.py`, `make_dist.ps1`, `run_test.ps1` (test automatici), `deskrun.c`, `disasm.py`, `xref.py`, `fn.py`, script di esportazione `ghidra\` |
| `NOTES.md` | come funzionano il gioco e il port, e le analisi dietro ogni correzione (in inglese) |

## Test

`tools\run_test.ps1` avvia il gioco su un desktop nascosto (lo schermo e la tastiera vera restano liberi), preme
tasti programmati ai secondi indicati, lo chiude e stampa cosa è successo. Nuova partita e camminata a destra:

```
powershell -File tools/run_test.ps1 -Seconds 60 -ShotsEvery 3 -Keys "31:Return 36:Return 46:Right+2500 50:Z"
```

`-Lang en` prova il gioco inglese; `-Actions "30:cmd * 32800;36:syskey * 13"` manda comandi di menu e Alt+tasti. Le
variabili d'ambiente lette da `ddraw.dll` sono elencate nel [README inglese](README.md#testing).

## Licenza

Il codice di questo repository è sotto [licenza MIT](LICENSE); `wrapper\src\third_party\stb_vorbis.c` è di pubblico
dominio (Sean Barrett). Hercules e i suoi dati appartengono ai rispettivi titolari dei diritti.

## Supporto

Questo progetto è gratuito. Se ti è utile, puoi [offrirmi un caffè su Ko-fi](https://ko-fi.com/xsauroxplayer).
