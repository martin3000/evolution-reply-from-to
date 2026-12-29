#!/usr/bin/env python3
"""Integration tests for evolution-reply-from-to.

Starts a real Evolution in an isolated environment (own HOME, own D-Bus
session with its own evolution-data-server, Xvfb) and drives it with the
GTK module rft-test-driver.so. Mails are only ever sent to a local SMTP
server on 127.0.0.1 that this script runs itself.

Usage: run-tests.py BUILD_DIR [--keep]
"""
import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import textwrap
import threading
import time
from email import message_from_bytes, policy
from pathlib import Path

ACC_A, ID_A, TR_A = "rft-acc-a", "rft-id-a", "rft-tr-a"
ACC_B, ID_B, TR_B = "rft-acc-b", "rft-id-b", "rft-tr-b"
NAME_A = "Test User"
IDENTITY_NAMES = {ID_A: NAME_A, ID_B: "Other User"}
EVOLUTION_TIMEOUT_S = 600  # whole run; a fresh profile starts slowly


# --------------------------------------------------------------------------
# Local SMTP server
# --------------------------------------------------------------------------

class SmtpSink:
    """Minimal SMTP server that accepts everything and stores it.

    Only plain SMTP without authentication or TLS, which is what the test
    transport is configured for.
    """

    def __init__(self):
        self.sock = socket.socket()
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(5)
        self.port = self.sock.getsockname()[1]
        self.mails = []  # dicts: mail_from, rcpt, data
        threading.Thread(target=self._serve, daemon=True).start()

    def _serve(self):
        """Accepts connections until the process ends."""
        while True:
            conn, _ = self.sock.accept()
            threading.Thread(target=self._session, args=(conn,), daemon=True).start()

    def _session(self, conn):
        """Handles one SMTP session.

        Args:
            conn: the accepted socket.
        """
        f = conn.makefile("rwb")

        def reply(line):
            f.write(line.encode() + b"\r\n")
            f.flush()

        reply("220 rft-test ESMTP")
        mail = {"mail_from": None, "rcpt": [], "data": b""}
        while True:
            line = f.readline()
            if not line:
                break
            cmd = line.decode(errors="replace").strip()
            up = cmd.upper()
            if up.startswith(("EHLO", "HELO")):
                reply("250-rft-test")
                reply("250 8BITMIME")
            elif up.startswith("MAIL FROM:"):
                mail = {"mail_from": cmd[10:].strip(), "rcpt": [], "data": b""}
                reply("250 OK")
            elif up.startswith("RCPT TO:"):
                mail["rcpt"].append(cmd[8:].strip())
                reply("250 OK")
            elif up == "DATA":
                reply("354 end with .")
                chunks = []
                while True:
                    d = f.readline()
                    if d in (b".\r\n", b".\n", b""):
                        break
                    # Undo dot-stuffing (RFC 5321 4.5.2).
                    chunks.append(d[1:] if d.startswith(b"..") else d)
                mail["data"] = b"".join(chunks)
                self.mails.append(mail)
                reply("250 queued")
            elif up == "QUIT":
                reply("221 bye")
                break
            else:
                reply("250 OK")
        conn.close()


# --------------------------------------------------------------------------
# Profile setup
# --------------------------------------------------------------------------

def write(path: Path, text: str) -> None:
    """Writes text, creating parent directories.

    Args:
        path: target file.
        text: content; leading indentation is removed.
    """
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(textwrap.dedent(text).lstrip())


def maildir(root: Path) -> None:
    """Creates an empty maildir with cur/new/tmp."""
    for sub in ("cur", "new", "tmp"):
        (root / sub).mkdir(parents=True, exist_ok=True)


def mail(folder: Path, uid: str, headers: str, n: int) -> None:
    """Stores one message in a maildir folder.

    Args:
        folder: maildir folder.
        uid: Camel uses the file name up to ':' as message UID.
        headers: header lines without Date/Message-ID.
        n: running number, gives each mail its own date and Message-ID.
    """
    body = (textwrap.dedent(headers).strip() + "\n"
            f"Date: Mon, 0{1 + n % 9} Dec 2026 10:00:00 +0100\n"
            f"Message-ID: <{uid}@rft-test.invalid>\n"
            "MIME-Version: 1.0\nContent-Type: text/plain; charset=utf-8\n\n"
            f"Testnachricht {uid}\n")
    (folder / "cur" / f"{uid}:2,S").write_text(body.replace("\n", "\r\n"))


def account_sources(src: Path, acc: str, ident: str, tr: str, name: str,
                    address: str, path: Path, smtp_port: int) -> None:
    """Writes the three ESource files of one maildir account.

    Args:
        src: ~/.config/evolution/sources
        acc, ident, tr: UIDs of account, identity and transport.
        name, address: identity name and address.
        path: maildir root.
        smtp_port: port of the local SMTP sink.
    """
    write(src / f"{acc}.source", f"""
        [Data Source]
        DisplayName={address}
        Enabled=true
        Parent=

        [Mail Account]
        BackendName=maildir
        IdentityUid={ident}
        NeedsInitialSetup=false

        [Maildir Backend]
        Path={path}
        FilterInbox=false
        """)
    write(src / f"{ident}.source", f"""
        [Data Source]
        DisplayName={address}
        Enabled=true
        Parent={acc}

        [Mail Identity]
        Address={address}
        Name={name}

        [Mail Submission]
        TransportUid={tr}
        SentFolder=folder://local/Sent
        UseSentFolder=true

        [Mail Composition]
        DraftsFolder=folder://local/Drafts
        """)
    write(src / f"{tr}.source", f"""
        [Data Source]
        DisplayName={address}
        Enabled=true
        Parent={acc}

        [Mail Transport]
        BackendName=smtp

        [Smtp Backend]
        Host=127.0.0.1
        Port={smtp_port}
        SecurityMethod=none

        [Authentication]
        Host=127.0.0.1
        Port={smtp_port}
        User=
        Method=
        RequireSecureConnection=false
        """)


def setup_profile(home: Path, smtp_port: int) -> None:
    """Creates accounts, messages, search folder and settings.

    Args:
        home: the isolated HOME.
        smtp_port: port of the local SMTP sink.
    """
    cfg, data = home / ".config", home / ".local/share"
    src = cfg / "evolution/sources"

    box_a, box_b = data / "rft-maildir-a", data / "rft-maildir-b"
    for box in (box_a, box_b):
        maildir(box)
    account_sources(src, ACC_A, ID_A, TR_A, NAME_A, "me@example.org", box_a, smtp_port)
    account_sources(src, ACC_B, ID_B, TR_B, IDENTITY_NAMES[ID_B], "me@example.com", box_b, smtp_port)

    common = "From: Sender <sender@foreign.de>\n"
    mail(box_a, "m01", common + "To: Shop <shop@example.org>\nSubject: Einfach", 1)
    mail(box_a, "m02", common + "To: a@other.com, \"Zwei\" <shop2@example.org>\nSubject: Zweiter", 2)
    mail(box_a, "m03", common + "To: someone@foreign.de\nCc: cc@example.org\nSubject: Nur Cc", 3)
    mail(box_a, "m04", common + "To: me@example.org\nSubject: Kontoadresse", 4)
    mail(box_a, "m05", common + "To: Liste <list@lists.example.net>, shop@example.org\n"
         "List-Id: <list.lists.example.net>\nList-Post: <mailto:list@lists.example.net>\n"
         "Subject: Liste", 5)
    mail(box_a, "m06", common + "To: vf@example.org\nSubject: RFT-VF Suchordner", 6)
    mail(box_b, "b01", common + "To: shop@example.com\nSubject: Deaktiviert", 7)

    # A saved reply draft carries the source headers of the original reply.
    local = data / "evolution/mail/local"
    for sub in ("", ".Drafts", ".Sent", ".Outbox", ".Templates"):
        maildir(local / sub if sub else local)
    # Without this marker Camel does not read ".Drafts" etc. as Maildir++
    # subfolders and creates its own special folders instead.
    (local / "..maildir++").write_text("")
    # POP accounts deliver into the local Inbox and record themselves in
    # X-Evolution-Source.
    mail(local, "p01", common + f"To: shop@example.org\nSubject: POP aktiv\nX-Evolution-Source: {ACC_A}", 9)
    mail(local, "p02", common + f"To: shop@example.com\nSubject: POP inaktiv\nX-Evolution-Source: {ACC_B}", 10)
    mail(local, "p03", common + "To: shop@example.org\nSubject: POP ohne Herkunft", 11)

    write(home / "draft-d01.eml",
          f"From: {NAME_A} <me@example.org>\nTo: sender@foreign.de\nSubject: Re: Einfach\n"
          f"X-Evolution-Identity: {ID_A}\n"
          f"X-Evolution-Source-Folder: folder://{ACC_A}/Inbox\n"
          "X-Evolution-Source-Message: m01\nX-Evolution-Source-Flags: ANSWERED SEEN\n"
          "Message-ID: <d01@rft-test.invalid>\nDate: Mon, 07 Dec 2026 10:00:00 +0100\n\n"
          "Entwurf\n")

    write(cfg / "evolution/mail/vfolders.xml", f"""
        <?xml version="1.0"?>
        <filteroptions>
          <ruleset>
            <rule enabled="true" grouping="all" source="incoming">
              <title>RFT Test</title>
              <partset>
                <part name="subject">
                  <value name="subject-type" type="option" value="contains"/>
                  <value name="subject" type="string"><string>RFT-VF</string></value>
                </part>
              </partset>
              <sources with="custom">
                <folder uri="folder://{ACC_A}/Inbox"/>
              </sources>
            </rule>
          </ruleset>
        </filteroptions>
        """)

    write(cfg / "evolution/reply-from-to.ini", f"""
        [{ACC_A}]
        Enabled=true

        [{ACC_B}]
        Enabled=false
        """)

    # GSETTINGS_BACKEND=keyfile reads and writes this file.
    write(cfg / "glib-2.0/settings/keyfile", """
        [org/gnome/evolution/mail]
        composer-show-from-override=false
        composer-mark-read-on-reply=false

        [org/gnome/evolution/shell]
        default-component-id='mail'
        start-offline=false
        """)


# --------------------------------------------------------------------------
# Cases and expectations
# --------------------------------------------------------------------------

INBOX_A, INBOX_B = f"folder://{ACC_A}/Inbox", f"folder://{ACC_B}/Inbox"
DRAFTS, LOCAL_INBOX = "folder://local/Drafts", "folder://local/Inbox"
VFOLDER = "folder://vfolder/RFT%20Test"

# name, folder, uid, action, flags, expected override address (None = no change)
CASES = [
    ("reply", INBOX_A, "m01", "mail-reply-sender", "", "shop@example.org"),
    ("reply-not-first", INBOX_A, "m02", "mail-reply-sender", "", "shop2@example.org"),
    ("reply-cc-only", INBOX_A, "m03", "mail-reply-sender", "", None),
    ("reply-own-address", INBOX_A, "m04", "mail-reply-sender", "", None),
    ("reply-all", INBOX_A, "m01", "mail-reply-all", "", None),
    ("reply-list", INBOX_A, "m05", "mail-reply-list", "", None),
    ("forward", INBOX_A, "m01", "mail-forward", "", None),
    ("redirect", INBOX_A, "m01", "mail-redirect", "", None),
    ("new-message", INBOX_A, "m01", "mail-message-new", "", None),
    ("draft-edit", DRAFTS, "file:{home}/draft-d01.eml", "mail-message-edit", "", None),
    ("disabled-account", INBOX_B, "b01", "mail-reply-sender", "", None),
    ("pop-local-inbox", LOCAL_INBOX, "p01", "mail-reply-sender", "", "shop@example.org"),
    ("pop-disabled-account", LOCAL_INBOX, "p02", "mail-reply-sender", "", None),
    ("local-no-source", LOCAL_INBOX, "p03", "mail-reply-sender", "", None),
    ("search-folder", VFOLDER, "m06", "mail-reply-sender", "", "vf@example.org"),
    ("browser-window", INBOX_A, "m01", "mail-reply-sender", "browser", "shop@example.org"),
    ("manual-edit-kept", INBOX_A, "m01", "mail-reply-sender", "manual", "manual@example.org"),
    ("send", INBOX_A, "m01", "mail-reply-sender", "send", "shop@example.org"),
]


def check(results: dict, smtp: SmtpSink, keyfile: Path) -> list:
    """Compares the driver records with the expectations.

    Args:
        results: case name -> record from the driver.
        smtp: the SMTP sink with received mails.
        keyfile: GSettings keyfile of the profile.
    Returns:
        list of (case, ok, detail).
    """
    out = []
    for name, _f, _u, _a, _fl, expected in CASES:
        r = results.get(name)
        if r is None:
            out.append((name, False, "kein Ergebnis"))
            continue
        if "error" in r:
            out.append((name, False, r["error"]))
            continue
        problems = []
        if expected is None:
            if r["override_visible"]:
                problems.append(f"Absender geändert auf {r['override_address']}")
        else:
            if not r["override_visible"] or r["override_address"] != expected:
                problems.append(f"erwartet {expected}, ist {r['override_address']!r} "
                                f"(sichtbar={r['override_visible']})")
            # The display name must be the one of the identity Evolution chose.
            want = IDENTITY_NAMES.get(r["identity"])
            if r["override_name"] != want:
                problems.append(f"Name {r['override_name']!r} statt {want!r} "
                                f"(Identität {r['identity']})")
        if r["global_show_override"]:
            problems.append("globale Einstellung composer-show-from-override verändert")
        if expected is not None and r["editor_changed"] and name != "manual-edit-kept":
            problems.append("Entwurf gilt als geändert")
        out.append((name, not problems, "; ".join(problems) or "ok"))

    # Sent mail: envelope and headers.
    sent = [m for m in smtp.mails if b"Subject: Re: Einfach" in m["data"]]
    if not sent:
        out.append(("send/smtp", False, "keine Mail am Test-SMTP-Server"))
    else:
        m = sent[-1]
        msg = message_from_bytes(m["data"], policy=policy.default)
        detail = (f"MAIL FROM {m['mail_from']}, From {msg['From']!r}, "
                  f"Sender {msg['Sender']!r}, Reply-To {msg['Reply-To']!r}")
        ok = (msg["From"] == f"{NAME_A} <shop@example.org>"
              and m["mail_from"].strip("<>").split()[0].strip("<>") == "shop@example.org"
              and msg["Sender"] is None and msg["Reply-To"] is None)
        out.append(("send/smtp", ok, detail))

    text = keyfile.read_text() if keyfile.exists() else ""
    ok = "composer-show-from-override=true" not in text
    out.append(("global-setting-after-run", ok, "unverändert false" if ok else text))
    return out


# --------------------------------------------------------------------------
# Main
# --------------------------------------------------------------------------

def kill_session(sid: int) -> None:
    """Terminates every process of the test session.

    D-Bus activated services leave the process group but keep the session
    id, so they are found via /proc.

    Args:
        sid: session id (pid of the session leader).
    """
    pids = []
    for entry in Path("/proc").iterdir():
        if entry.name.isdigit():
            try:
                fields = (entry / "stat").read_text().rsplit(")", 1)[1].split()
            except OSError:
                continue
            # Field 6 of /proc/PID/stat is the session id.
            if int(fields[3]) == sid:
                pids.append(int(entry.name))
    for sig in (signal.SIGTERM, signal.SIGKILL):
        for pid in pids:
            try:
                os.kill(pid, sig)
            except ProcessLookupError:
                pass
        time.sleep(1)


def main() -> int:
    """Runs the suite.

    Returns:
        process exit code, 0 if all checks pass.
    """
    ap = argparse.ArgumentParser()
    ap.add_argument("build_dir", type=Path)
    ap.add_argument("--keep", action="store_true", help="Testprofil nicht löschen")
    ap.add_argument("--only", help="nur diese Fälle (Komma-Liste), zur Fehlersuche")
    ap.add_argument("--user-module", action="store_true",
                    help="Modul in das Benutzer-Modulverzeichnis des Testprofils kopieren "
                         "(testet die Installation ohne sudo; nur sinnvoll, wenn das Modul "
                         "nicht im Systemverzeichnis liegt)")
    args = ap.parse_args()
    if args.only:
        wanted = set(args.only.split(","))
        CASES[:] = [c for c in CASES if c[0] in wanted]
    build = args.build_dir.resolve()

    home = build / "itest-home"
    shutil.rmtree(home, ignore_errors=True)
    home.mkdir()
    smtp = SmtpSink()
    setup_profile(home, smtp.port)
    if args.user_module:
        rel = subprocess.run(["pkg-config", "--variable=moduledir", "evolution-shell-3.0"],
                             capture_output=True, text=True, check=True).stdout.strip()
        prefix = subprocess.run(["pkg-config", "--variable=prefix", "evolution-shell-3.0"],
                                capture_output=True, text=True, check=True).stdout.strip()
        target = home / ".local/share/evolution/modules" / os.path.relpath(rel, prefix)
        target.mkdir(parents=True)
        shutil.copy2(build / "module-reply-from-to.so", target)

    cases_file = home / "cases.txt"
    cases_file.write_text("".join(f"{n}|{f}|{u.format(home=home)}|{a}|{fl}\n"
                                  for n, f, u, a, fl, _ in CASES))
    result_file = home / "result.jsonl"
    log_file = home / "evolution.log"

    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("DBUS_", "XDG_", "WAYLAND", "GTK_", "GIO_"))}
    env.update({
        "HOME": str(home),
        "XDG_CONFIG_HOME": str(home / ".config"),
        "XDG_DATA_HOME": str(home / ".local/share"),
        "XDG_CACHE_HOME": str(home / ".cache"),
        "GSETTINGS_BACKEND": "keyfile",
        "GTK_MODULES": str(build / "rft-test-driver.so"),
        "RFT_MODULE": str(build / "module-reply-from-to.so"),
        "RFT_RESULT": str(result_file),
        "RFT_CASES": str(cases_file),
        "G_MESSAGES_DEBUG": "evolution-reply-from-to",
        "NO_AT_BRIDGE": "1",
        "GDK_BACKEND": "x11",
        "LIBGL_ALWAYS_SOFTWARE": "1",
        "WEBKIT_DISABLE_COMPOSITING_MODE": "1",
        # bubblewrap cannot set up its D-Bus proxy in the throwaway profile;
        # the test only shows locally generated mails.
        "WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS": "1",
    })
    cmd = ["dbus-run-session", "--", "xvfb-run", "-a", "-s", "-screen 0 1280x1024x24",
           "evolution"]
    with open(log_file, "w") as log:
        # Own process group: D-Bus activated helpers (EDS, WebKit, portals)
        # would otherwise outlive the run.
        proc = subprocess.Popen(cmd, env=env, stdout=log, stderr=subprocess.STDOUT,
                                start_new_session=True)
        try:
            proc.wait(timeout=EVOLUTION_TIMEOUT_S)
        except subprocess.TimeoutExpired:
            print(f"Evolution nach {EVOLUTION_TIMEOUT_S} s abgebrochen")
        finally:
            kill_session(proc.pid)

    results = {}
    if result_file.exists():
        for line in result_file.read_text().splitlines():
            r = json.loads(line)
            results[r["case"]] = r
    print("Modul:", results.get("module", {}).get("path", results.get("module")))
    if "startup" in results:
        print("Start fehlgeschlagen:", results["startup"].get("error"))

    rows = check(results, smtp, home / ".config/glib-2.0/settings/keyfile")
    width = max(len(r[0]) for r in rows)
    for name, ok, detail in rows:
        print(f"{'OK  ' if ok else 'FAIL'} {name:<{width}}  {detail}")
    failed = sum(1 for r in rows if not r[1])
    print(f"\n{len(rows) - failed}/{len(rows)} bestanden; Log: {log_file}")

    if not args.keep and not failed:
        shutil.rmtree(home, ignore_errors=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
