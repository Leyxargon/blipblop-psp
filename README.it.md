# Blip & Blop: Balls of Steel — PSP

**Versione stabile 1.1** · Collaudata su PSP fisica

[English](README.md) | [Italiano](README.it.md)

**Sviluppo assistito dall'IA:** Questo porting per PSP è stato sviluppato con il supporto dell'IA per l'implementazione, l'ottimizzazione, il debugging, la localizzazione e la documentazione. Ho guidato lo sviluppo del progetto ed effettuato i test e il collaudo sulla mia PSP 1004.

Porting nativo non ufficiale per PlayStation Portable del run-and-gun del 2002 sviluppato da LOADED Studio, basato sul [progetto sorgente SDL2 di Ben Karaban](https://github.com/benkaraban/blip-blop).

Vesti i panni di Blip o Blop e fatti strada in un mondo caotico popolato da parodie dissacranti, nemici bizzarri, armi potenti e impegnativi scontri con i boss. Il porting preserva la campagna originale, lo stile grafico, la colonna sonora e l'umorismo irriverente del gioco, adattandolo all'hardware della console portatile.

## Caratteristiche

- Campagna originale completa in giocatore singolo, con tutti e dodici i livelli, bonus e combattimenti contro i boss.
- Implementazione nativa per PSP mediante PSPSDK e accelerazione grafica hardware tramite Graphics Engine (GE).
- Ottimizzazioni del rendering, dello scrolling, della memoria, dell'audio e del frame pacing, pensate per i 32 MB di RAM della PSP originale.
- Visualizzazione alla risoluzione nativa PSP di 480 × 272 pixel.
- Supporto inglese e italiano, con menu, dialoghi, briefing e risorse grafiche localizzati.
- Controlli adattati alla PSP, supporto opzionale alla levetta analogica e guida ai comandi integrata.
- Regolazione indipendente del volume di musica ed effetti sonori.
- Sistema Savedata nativo per impostazioni e record, con opzioni di salvataggio e caricamento automatico e manuale.
- Tastiera nativa PSP per l'inserimento dei nomi nella classifica.
- Distribuzione standalone: tutte le risorse sono incorporate in un unico `EBOOT.PBP`, senza directory di asset esterne.
- Logging diagnostico disabilitato nella release pubblica.

## Download e installazione

Il gioco è disponibile su [PSPStore](https://pspstore.baboonlabs.io/app/blip-blop-balls-of-steel). Le versioni compilate possono inoltre essere distribuite nella sezione GitHub Releases di questo repository.

1. Scarica il file `EBOOT.PBP` della release.
2. Crea una cartella dedicata nella memoria della PSP, ad esempio `PSP/GAME/BLIPBLOP/`.
3. Copia `EBOOT.PBP` nella cartella.
4. Accedi alla sezione **Gioco** della XMB e avvia *Blip & Blop: Balls of Steel*.

La struttura finale deve essere simile alla seguente:

```text
PSP/
└── GAME/
    └── BLIPBLOP/
        └── EBOOT.PBP
```

È necessario un ambiente PSP che supporti l'avvio di homebrew. Non occorre copiare o estrarre ulteriori risorse del gioco. Impostazioni e record vengono memorizzati separatamente attraverso il sistema Savedata nativo della PSP.

## Comandi

| Comando PSP | Azione |
| --- | --- |
| Croce direzionale | Movimento |
| Levetta analogica | Movimento (se abilitata nelle Opzioni) |
| Quadrato | Spara |
| X | Salta |
| Cerchio | Arma speciale |
| L / R | Cambia arma |
| START | Pausa |

La guida ai comandi è disponibile nel menu Opzioni in entrambe le lingue.

## Compatibilità e problemi noti

La versione 1.00 è stata collaudata positivamente su una PSP-1004 reale con 32 MB di RAM e custom firmware ARK-5. La compatibilità con tutti i modelli PSP, le diverse configurazioni firmware e gli emulatori non è stata accertata.

Un utente ha segnalato uno schermo nero prima della cinematica introduttiva su un'altra PSP-1000. La causa non è ancora stata confermata. Se riscontri questo problema, segnalalo attraverso GitHub Issues indicando modello PSP, firmware e custom firmware, plugin attivi, tipo di memoria utilizzata ed eventuale comparsa del selettore della lingua o del dialogo Savedata. Non eliminare i salvataggi esistenti durante la diagnosi senza averne prima effettuato una copia.

## Compilazione dai sorgenti

Il repository contiene i sorgenti, il codice e le patch specifiche per PSP, le risorse modificabili, i dati di localizzazione e gli strumenti necessari alla compilazione della release standalone.

L'ambiente di sviluppo utilizza PSPDEV / PSPSDK, CMake, Ninja e Python su Linux o WSL2. Consulta le istruzioni di compilazione in [AGENTS.md](AGENTS.md) e la [documentazione tecnica](docs/) per i requisiti esatti della toolchain, i parametri di configurazione, la preparazione delle risorse e i comandi di rilascio. Utilizza la pipeline di compilazione e packaging esistente, senza modificare manualmente i file runtime generati.

Lo snapshot consolidato dei sorgenti della 1.00 è stato verificato mediante una compilazione isolata che ha riprodotto byte per byte l'EBOOT collaudato, comprese le sezioni PBP e le 1.143 risorse incorporate. Il risultato si riferisce all'ambiente di compilazione di riferimento e non garantisce output identici con ogni versione della toolchain.

## Sviluppo e localizzazione

Sono benvenute segnalazioni di bug, proposte di modifica e nuove traduzioni, nel rispetto dei diritti e delle condizioni di distribuzione del materiale originale.

La documentazione del progetto è pensata per consentire sia agli sviluppatori sia agli agenti di programmazione assistita di comprendere l'implementazione esistente senza dover accedere allo storico privato dello sviluppo. Inizia da [AGENTS.md](AGENTS.md), quindi consulta la [documentazione tecnica](docs/) e il [changelog](CHANGELOG.md).

Le nuove localizzazioni devono preservare gli identificativi delle stringhe, la compatibilità dei font e il formato Savedata esistente, includendo le risorse grafiche tradotte necessarie. Utilizza gli strumenti di packing e packaging standalone già presenti. Rispetta il limite hardware di 32 MB di RAM ed evita il caricamento integrale dell'archivio delle risorse in memoria o la sua estrazione sulla memoria di archiviazione.

## Credits e attribuzioni

- **Gioco originale (2002):** LOADED Studio e i contributori originali.
- **Progetto sorgente SDL2 di riferimento:** Ben Karaban e i relativi contributori — [benkaraban/blip-blop](https://github.com/benkaraban/blip-blop).
- **Porting nativo PSP e localizzazione italiana (2026):** il manutentore di questo progetto.

I credits originali del gioco sono stati preservati. Si tratta di un porting homebrew indipendente e non ufficiale, non di una pubblicazione ufficiale degli sviluppatori originali o di Sony.

Il codice originale, la grafica, l'audio e gli altri materiali di terze parti rimangono soggetti ai rispettivi diritti e alle condizioni applicabili. L'attribuzione non costituisce una concessione di licenza. Fai riferimento alle licenze e alle attribuzioni applicabili che accompagnano i materiali sorgente.

## Avvertenza sui contenuti

Il gioco originale contiene violenza di tipo cartoonesco, linguaggio volgare, umorismo nero e rappresentazioni satiriche di personaggi immaginari.
