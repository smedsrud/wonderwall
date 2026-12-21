# Retning

Vi lager ikke flere innebygde (native) WonderWall-verktøy. Nye verktøy blir
HTML-"applets" som vises i cellene. Støtten for applets lages fra Claude-appen,
ikke her i VS Code.

De innebygde appene som finnes, blir som de er: klokke (også med tideler),
countdown, days without incidents, jordklode (POC) og nyheter (RSS).

## Applet-kandidater

- [ ] Days without incidents som teller på ordentlig: antall dager siden
      siste hendelse (lagret, så den overlever omstart), og en måte å
      nullstille den på. Lappen med håndskrevet 0 kan vises en stund etter en
      nullstilling.
- [ ] Notat til neste skift (announcement): en enkel teksteditor. Eller wiki /
      OS Notes i stedet for en egen?
- [ ] Meme-app.
- [ ] Graf-app som henter data fra en JSON-fil.
- [ ] Jordklode som applet (JavaScript/canvas). Den innebygde kloden blir som
      den er. Ruter mellom to eller flere punkter som følger krumningen
      (storsirkel), med en liten bue over bakken, skjult på baksiden, og et
      fly eller en prikk som glir langs ruten. Videre, hvis bruksområdet blir
      klart: mer detaljerte kart, bytte fokus mellom pins, dag og natt.

## WonderWall selv

- [x] Støtte for HTML-applets: `apps/<mappe>/index.html`, godkjent i Admin View
      (hash av mappen i katalogen), egen nettleserprofil per celle, uten
      nettverk og popup-vinduer som standard. Se docs/applets.md.
- [x] Veggens typografi: én tekststørrelse i profilen (`textSize`), tre nivåer
      (display, body, small), wall.css satt inn i applets, `size` i app.json
      (form og linjer) som veggen tilpasser cellene til som for video, RSS med
      feedens navn og logo. Se docs/applets.md.
- [ ] Typografi og størrelse testet med ekte nettlesere og skjermer på alle
      tre plattformer (Windows-gliding og macOS-nettverksblokkering er ikke
      kjørt ennå).
- [ ] CPU og minne per celle i Admin View, og grenser som starter en applet
      på nytt eller stopper den.
- [ ] Applets testet med ekte Chrome/Edge/Chromium på alle tre plattformer.
- [x] Veggens nivå: Brick Wall (ingenting flytter seg), Adaptive Wall
      (standard: video, og applets med én fast form) og Shape Shifter (alle
      ønsker). Video får formen sin først. Admin View: celle, innhold og vegg
      hver for seg; blå ramme der veggen tilpasser, lyseblå på Brick.
- [ ] Refresh: celler (nettsider og applets) må kunne ha et refresh-intervall,
      og det må kunne skrus helt av. På vent: det må virke likt på alle
      plattformer, og på Windows/Linux er nettsidene egne Chromium-prosesser
      som veggen ikke ser inn i. Ønsket oppførsel: clean (på egen adresse) /
      dirty (noen har navigert bort: regelen venter til siden er tilbake),
      behold scroll, intervall og fast klokkeslett, ingen refresh mens video
      spilles, HTTP-koder (404, 503 ...) synlige i Admin View, et pause-ikon
      på veggen når regelen står på vent.
- [ ] Meldingsbuss mellom applets: **venter på en use case.** Der to applets
      trenger det samme, er én applet over begge cellene enklere og sikrere.
      Skissen med en lyttende port på 127.0.0.1 er forkastet (ny angrepsflate:
      andre prosesser, DNS rebinding/CSRF mot localhost, HTTP-tolkning i C++).
      Mulige use caser: én handling som påvirker flere celler; bare én kilde med
      nettverk; jordkloden som følger det nyhetsruten viser. Hvis det kommer:
      - Først en strøm én vei, fra WonderWall til applets (veggen henter og
        skriver data, applets bare leser), som RSS i dag.
      - Trengs applet til applet, uten socket: inn til appleten via en fil i
        dens egen kopi (`bus.js`, JSON pakket ut med `JSON.parse`, lastet på
        nytt med `<script>`), ut via vindustittelen (veggen leser bare titler fra
        applet-celler den selv har startet, kjent på PID). Mac: WebKits lukkede
        kanal (`WKScriptMessageHandler`).
      - Emner erklært i `app.json` (en del av den godkjente hashen), grense på
        størrelse og antall per sekund, siste melding per emne, data og aldri
        HTML (`textContent`).
      - Prøves først: at Chromium i app-modus gir sidetittelen uendret som
        vindustittel (Linux og Windows) og hvor lang den kan være; at `bus.js`
        ikke hentes fra cache; at om lag ett sekund forsinkelse holder.
- [ ] Scheduling av celler?

# Gjenstår

Funksjonene er de samme på alle tre plattformer: Admin View, de innebygde
appene, logo, scramble av hele skjermen (F9, 0-4) og per celle,
config/--send. Under er det som ikke er ferdig eller ikke testet.

## Windows

- [ ] Ikke testet på ekte maskin, bare på CI-desktopen (GitHub runner).
- [ ] Ikke testet med ekte nettlesere (Edge/Chrome i kiosk) i cellene.
- [ ] Scramble kan i sjeldne tilfeller blinke bak et program som hele tiden
      gjør seg selv "topmost". Full løsning er UIAccess: signert program
      installert i Program Files.
- [ ] Masker over scramblede celler flytter ikke programmer som legger seg
      "topmost" over dem (det gjør bare hel-skjerm-scramble).
- [ ] Endret skjermoppløsning mens WonderWall kjører: cellemaskene lages
      bare ved start og ved Save.
- [ ] Oppsett som kiosk: WonderWall som shell, automatisk innlogging,
      skript for dette.
- [ ] Installasjonspakke (MSI) for offline installasjon.
- [ ] Kan ikke kompileres på Mac-en, bare i CI.

## Linux (X11)

- [x] e2e-x11 feilet på 33a077d (scramble per celle). Kom ikke igjen; testen
      viser nå logger ved feil.
- [ ] Bare testet i Xvfb (virtuell skjerm), ikke på ekte maskin.
- [ ] Ikke testet med ekte nettlesere (Chromium/Firefox i kiosk) i cellene.
- [ ] Teksten (nyheter, rulletekst v4) bruker X-core-fonter: uten skalerbare
      fonter (fonts-dejavu-core / xfonts-scalable) blir den liten og grov.
- [ ] Endret skjermoppløsning mens WonderWall kjører: cellemaskene lages
      bare ved start og ved Save.
- [ ] Oppsett som kiosk: egen X-sesjon med WonderWall som window manager,
      automatisk innlogging, skript for dette.
- [ ] Installasjonspakke (.deb) for offline installasjon.

## macOS

- [x] Fullskjerm i YouTube fyller ikke cellen. Årsak: WKWebView har ikke
      onfullscreenchange, så YouTube lyttet aldri. Skriptet legger det til.

## Alle plattformer

- [ ] Bare én skjerm støttes.
- [ ] Logo og scramble-bilder må være PNG (SVG eksporteres til PNG først).
- [x] PR #7 (feat/admin-everywhere) merges til development med
      "Create a merge commit" når CI er grønn.
- [x] YouTube-spillerens egen knapp for å gå ut av fullskjerm (testet på Mac
      med et lite WKWebView-program, sammen med Esc).
