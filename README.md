# evolution-reply-from-to

Modul für GNOME Evolution: Bei **„Antworten“** wird die Adresse aus „An:“ der
Originalmail als Absender eingetragen, wenn ihre Domain für das Konto
freigegeben ist. Gedacht für Catch-all-Domains: Man antwortet mit der Adresse,
an die geschrieben wurde, ohne dafür Aliasse anzulegen.

Gebaut und getestet mit Evolution 3.52.3 unter Ubuntu 24.04.

## Verhalten

- Nur bei „Antworten“. Nichts ändert sich bei „Allen antworten“, „An Liste
  antworten“, Weiterleiten, Umleiten, neuen Mails und beim Bearbeiten von
  Entwürfen.
- Nur für Konten, in denen es eingeschaltet ist (Standard: aus). Maßgeblich ist
  das Konto, in dem die Originalmail liegt. Liegt sie in „Auf diesem Rechner“
  (POP-Konten laden dorthin), gilt das Konto, das die Mail abgeholt hat
  (Kopfzeile `X-Evolution-Source`).
- Ausgewertet wird nur „An:“, nie „Cc:“. Genommen wird die erste Adresse, deren
  Domain für das Konto eingetragen ist. Der Vergleich ist exakt und ohne
  Groß-/Kleinschreibung; Unterdomains passen nicht (`mx.example.org` passt nicht
  zu `example.org`). Eine fremde Adresse wird nie eingetragen.
- Ohne Treffer bleibt alles, wie Evolution es vorschlägt. Ebenso, wenn
  Evolution diese Adresse schon selbst gewählt hat (Kontoadresse oder Alias).
- Die Adresse wird einmal beim Öffnen gesetzt. Spätere Änderungen von Hand
  bleiben erhalten. Konto, Transport (SMTP-Server) und Anzeigename bleiben die
  der Identität, die Evolution ausgewählt hat.
- Technisch blendet das Modul in diesem einen Antwortfenster das Feld zum
  Überschreiben des Absenders ein. Die globale Einstellung „Absender-Feld
  anzeigen“ (`composer-show-from-override`) bleibt dabei unverändert.

## Voraussetzungen

```
sudo apt install build-essential cmake evolution-dev libebook1.2-dev libecal2.0-dev libedata-book1.2-dev libedata-cal2.0-dev
```

Für die Integrationstests zusätzlich: `xvfb` (`xvfb-run`) und `dbus` (`dbus-run-session`).

Evolution muss als normales Systempaket installiert sein. Flatpak und Snap
laden keine Module aus dem System.

## Bauen und installieren

Installiert wird nur die Datei `module-reply-from-to.so`. Evolution lädt
Module aus zwei Verzeichnissen; das Modul gehört in **genau eines** davon.

### Für den eigenen Benutzer (ohne sudo)

```
cmake -S . -B build -DUSER_INSTALL=ON
cmake --build build
cmake --install build
evolution --force-shutdown
```

Seit evolution-data-server 3.40 durchsucht Evolution zusätzlich
`~/.local/share/evolution/modules/`, aber nicht direkt dieses Verzeichnis: Es
hängt den System-Modulpfad ohne sein Präfix an. Unter Ubuntu (Präfix `/usr`,
Modulpfad `/usr/lib/evolution/modules`) ist das

```
~/.local/share/evolution/modules/lib/evolution/modules/
```

Unter Distributionen mit `/usr/lib64` entsprechend `…/modules/lib64/evolution/modules/`.
CMake berechnet den Pfad mit `pkg-config` selbst und zeigt ihn beim
Konfigurieren an. Ist `XDG_DATA_HOME` gesetzt, liegt er dort statt unter
`~/.local/share`.

### Für alle Benutzer (mit sudo)

```
cmake -S . -B build
cmake --build build
sudo cmake --install build
evolution --force-shutdown
```

Ziel ist das System-Modulverzeichnis (`pkg-config --variable=moduledir
evolution-shell-3.0`, unter Ubuntu `/usr/lib/evolution/modules`).

### Nicht beides gleichzeitig

Liegt das Modul in beiden Verzeichnissen, lädt Evolution beide Kopien. Die
zweite scheitert dann mit Meldungen wie
`Two different plugins tried to register 'RftContent'`; wirksam bleibt die
Fassung aus dem Systemverzeichnis, auch wenn die im Benutzerverzeichnis neuer
ist. Vor einem Wechsel die andere Kopie entfernen (siehe Deinstallation).

Das Modul erscheint **nicht** unter Bearbeiten → Plugins: Das ist eine Liste
der alten Plugin-Schnittstelle, Module tauchen dort nie auf.

## Konfiguration

Bearbeiten → Konten → Konto bearbeiten → Seite **„Antwort-Absender“**:

- Schalter „Bei ‚Antworten‘ die Adresse aus ‚An:‘ … verwenden“
- **Domains**: durch Komma getrennt. Leer bedeutet: Domain der Kontoadresse.
  Unterdomains einzeln eintragen.

Gespeichert wird beim Klick auf „OK“, in
`~/.config/evolution/reply-from-to.ini` (eine Gruppe je Konto-UID):

```ini
[0123456789abcdef0123456789abcdef01234567]
Enabled=true
Domains=example.org;mx.example.org;
```

Die Datei darf man auch von Hand bearbeiten; sie wird bei jeder Antwort neu
gelesen. Die Einstellungen liegen nicht in den Kontoeinstellungen von
Evolution, weil eine eigene Erweiterung dort zusätzlich ein Modul im
Evolution-Datenserver bräuchte.

## Fehlersuche

```
G_MESSAGES_DEBUG=evolution-reply-from-to evolution
```

Pro Antwort steht dann im Terminal, welches Konto erkannt wurde und warum der
Absender gesetzt wurde oder nicht.

## Deinstallation

```
xargs rm -v < build/install_manifest.txt
evolution --force-shutdown
```

Bei einer Installation für alle Benutzer `sudo` davor setzen.

Ohne Build-Verzeichnis die Datei direkt löschen:

```
rm ~/.local/share/evolution/modules/lib/evolution/modules/module-reply-from-to.so
sudo rm /usr/lib/evolution/modules/module-reply-from-to.so
```

Die Einstellungen entfernt `rm ~/.config/evolution/reply-from-to.ini`.

## Nach einem Evolution-Update neu bauen

Das Modul greift auf interne Schnittstellen von Evolution zu, die sich zwischen
Versionen ändern können. Nach einem Update von Evolution (auch einem
Ubuntu-Sicherheitsupdate) neu bauen und installieren:

```
rm -rf build
cmake -S . -B build && cmake --build build
sudo cmake --install build
```

Bei der Installation für den eigenen Benutzer `-DUSER_INSTALL=ON` beim
Konfigurieren angeben und `cmake --install build` ohne `sudo` aufrufen.

Die Tests danach laufen lassen (siehe unten). Startet Evolution nach einem
Update nicht mehr oder stürzt beim Antworten ab, zuerst das Modul entfernen.

Ab Evolution 3.56 sind die Aktionen von GtkAction auf EUIAction umgestellt;
der Testtreiber muss dann angepasst werden, das Modul selbst vermutlich nicht.

## Tests

```
ctest --test-dir build --output-on-failure
python3 tests/integration/run-tests.py build
```

**Unit-Tests** (`tests/test-pick.c`, GLib-Testframework): ein Treffer, Treffer
nicht an erster Stelle, mehrere Treffer, nur Cc, nur fremde Adressen, „An:“
fehlt oder ist defekt, ähnliche Domain, Unterdomain, Groß-/Kleinschreibung,
kodierte Namen (auch ein Anzeigename, der wie eine passende Adresse aussieht),
Gruppensyntax, Domainliste, Einstellungsdatei.

**Integrationstests** (`tests/integration/`): Ein echtes Evolution läuft unter
Xvfb mit eigenem HOME und eigenem D-Bus, also auch mit eigenem
Evolution-Datenserver. Dein normales Profil wird nicht berührt. Der Testtreiber
`rft-test-driver.so` wird per `GTK_MODULES` in Evolution geladen und löst die
echten Aktionen aus (kein Simulieren von Tastendrücken). Geprüft werden:

- Antworten (Treffer, Treffer nicht an erster Stelle, nur Cc, Kontoadresse)
- Allen antworten, An Liste antworten, Weiterleiten, Umleiten, neue Mail,
  gespeicherten Antwort-Entwurf bearbeiten
- deaktiviertes Konto
- POP-Fall: Mail in „Auf diesem Rechner“ mit `X-Evolution-Source` eines aktiven
  und eines inaktiven Kontos sowie ohne Herkunft
- Suchordner
- Mail im eigenen Nachrichtenfenster
- Änderung von Hand bleibt erhalten
- Fenster gilt nicht als geändert (keine Entwurfsfrage beim Schließen)
- globale Einstellung `composer-show-from-override` bleibt unverändert
- Versand an einen lokalen Test-SMTP-Server auf 127.0.0.1 (keine echten Mails):
  `MAIL FROM`, `From`, `Sender` und `Reply-To`

Ist das Modul im Systemverzeichnis installiert, testet die Suite diese
Fassung, sonst die aus `build/`. Beides gleichzeitig geht nicht, weil Evolution
das installierte Modul immer lädt. Eine Kopie im eigenen Benutzerverzeichnis
stört nicht: Die Tests laufen mit eigenem HOME. Mit `--user-module` legt die
Suite das gebaute Modul in das Benutzer-Modulverzeichnis des Testprofils und
prüft so die Installation ohne sudo (nur aussagekräftig, wenn im
Systemverzeichnis keins liegt).

Für die Tests ist die WebKit-Sandbox abgeschaltet, weil sie im Wegwerf-Profil
nicht startet. Angezeigt werden dort nur selbst erzeugte Testmails.

## Einschränkungen

- **„Alternative Antwort“** und Antworten aus einer separat geöffneten
  `.eml`-Datei lösen das Ereignis nicht aus; dort bleibt der Absender, wie
  Evolution ihn wählt.
- **Antworten im Ordner „Gesendet“** behandelt Evolution intern als „Allen
  antworten“; das Modul greift dort nicht.
- **Identität bei POP-Mails:** Für Mails in „Auf diesem Rechner“ wählt
  Evolution die Identität (und damit Anzeigename und SMTP-Server) selbst,
  meist das Standardkonto. Das Modul ändert daran nichts; es setzt nur die
  Adresse, wenn das abholende Konto freigegeben ist.
- **Konto im Antwortfenster wechseln:** Wechselt man dort von Hand das Konto,
  stellt Evolution die Verbindung des Absender-Felds zur globalen Einstellung
  wieder her. Ist „Absender-Feld anzeigen“ global aus, verschwindet das Feld,
  und es gilt wieder die Kontoadresse.
- **PGP und S/MIME:** Signiert wird mit dem Schlüssel des Kontos (eingetragene
  Schlüssel-ID, sonst der Schlüssel zur Kontoadresse) bzw. mit dem
  S/MIME-Zertifikat des Kontos, nicht mit einem Schlüssel zur eingetragenen
  Adresse. Die Signatur ist gültig, aber Empfänger können warnen, dass die
  Adresse in der Signatur nicht zum Absender passt. Verschlüsselung ist nicht
  betroffen. Auch die Domain der Message-ID kommt von der Kontoadresse.
- **Gruppensyntax in „An:“** (`Team: a@x.de, b@y.de;`): Camel 3.52 zerlegt das
  letzte Mitglied einer Gruppe falsch; diese Adresse wird dann übersprungen,
  nie durch eine fremde ersetzt.
- **Abweichung von den ursprünglichen Annahmen:** Im Hauptfenster löst
  Evolution 3.52 „composer-created“ auf der Mail-Inhaltsansicht
  (`EMailShellContent`) aus, nicht auf `EMailPanedView`. Das Modul hängt sich
  deshalb zusätzlich an `EShellContent` und reagiert dort nur auf Mail-Ansichten.

## Nicht getestet

- Die Seite „Antwort-Absender“ im Kontoeditor wird von den automatischen Tests
  nicht bedient; sie wurde nur von Hand benutzt.
- PGP- und S/MIME-Signaturen (nur im Quellcode geprüft, siehe oben).
- IMAP- und EWS-Konten (getestet: Maildir-Konten und der lokale Ordner mit
  `X-Evolution-Source`, wie ihn POP-Konten erzeugen).
- Kontowechsel von Hand im Antwortfenster.
- Andere Evolution-Versionen als 3.52.3.

## Aufbau

| Datei | Inhalt |
|---|---|
| `src/rft-pick.c` | Adressauswahl, reine Funktion ohne GTK |
| `src/rft-config.c` | Einstellungsdatei lesen und schreiben |
| `src/rft-account.c` | Konto → Standard-Domain, gültige Domainliste |
| `src/rft-reply.c` | Reaktion auf „composer-created“, Absender setzen |
| `src/rft-config-page.c` | Seite im Kontoeditor |
| `src/module.c` | Einstiegspunkt des Moduls |
| `tests/test-pick.c` | Unit-Tests |
| `tests/integration/` | Testtreiber und Testablauf |
