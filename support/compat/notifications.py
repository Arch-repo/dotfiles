#!/usr/bin/python3
"""Local notification archive and timed DND. Message text is never executed."""
from pathlib import Path
from html.parser import HTMLParser
import fcntl
import json
import os
import signal
import sqlite3
import subprocess
import sys
import time
import uuid

DATA = Path(os.environ.get('XDG_DATA_HOME', str(Path.home()/'.local/share')))/'anto426/notifications'
STATE = Path(os.environ.get('XDG_STATE_HOME', str(Path.home()/'.local/state')))/'anto426/notifications'
UNIT = 'anto-notifications-resume'


class PlainText(HTMLParser):
    def __init__(self, text):
        super().__init__(convert_charrefs=True)
        self.parts = []
        self.feed(text)

    def handle_data(self, data):
        self.parts.append(data)

    def handle_starttag(self, tag, attrs):
        if tag in ('br', 'p', 'div'):
            self.parts.append('\n')


def plain(text):
    return ''.join(PlainText(str(text)).parts).strip()


def prune(db):
    db.execute('DELETE FROM history WHERE time < ?', (time.time()-30*86400,))
    db.execute('DELETE FROM history WHERE rowid NOT IN (SELECT rowid FROM history ORDER BY time DESC LIMIT 500)')


def database():
    DATA.mkdir(parents=True, exist_ok=True, mode=0o700)
    db = sqlite3.connect(DATA/'history.sqlite3', timeout=3)
    db.execute('CREATE TABLE IF NOT EXISTS history (scope TEXT, id INTEGER, time REAL, app TEXT, summary TEXT, body TEXT, urgency INTEGER, PRIMARY KEY(scope,id))')
    db.execute('CREATE TABLE IF NOT EXISTS metadata (key TEXT PRIMARY KEY, value TEXT)')
    # Import once; retain the original legacy archive untouched.
    if not db.execute("SELECT 1 FROM metadata WHERE key='imported-tsv'").fetchone():
        legacy = DATA/'history.tsv'
        if legacy.exists():
            for i, line in enumerate(legacy.read_text(errors='replace').splitlines()[-500:]):
                fields = line.split('\t', 3)
                if len(fields) == 4 and fields[0].isdigit():
                    db.execute('INSERT OR IGNORE INTO history VALUES (?,?,?,?,?,?,?)', ('legacy', i, int(fields[0]), *fields[1:], 1))
        db.execute("INSERT INTO metadata VALUES ('imported-tsv','1')")
    prune(db)
    db.commit()
    (DATA/'history.sqlite3').chmod(0o600)
    return db


def store(db, scope, ident, args):
    app, _, _, summary, body, _, hints, _ = args
    if hints.get('transient', False) or not (summary or body):
        return
    db.execute('INSERT OR REPLACE INTO history VALUES (?,?,?,?,?,?,?)',
               (scope, ident, time.time(), str(app)[:256], plain(summary)[:2048], plain(body)[:16384], int(hints.get('urgency', 1))))
    prune(db)
    db.commit()


def client(*args):
    return subprocess.check_output(['swaync-client', *args, '-sw'], text=True, timeout=4).strip()


def cancel_timer():
    subprocess.run(['systemctl', '--user', 'stop', UNIT+'.timer', UNIT+'.service'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=4)
    (STATE/'snooze.json').unlink(missing_ok=True)


def snooze(minutes):
    if minutes not in (15, 30, 60, 120):
        raise ValueError('Durata Non disturbare non valida')
    cancel_timer()
    STATE.mkdir(parents=True, exist_ok=True, mode=0o700)
    token = uuid.uuid4().hex
    previous = client('-D')
    client('-dn')
    try:
        subprocess.run(['systemd-run', '--user', '--quiet', '--collect', '--unit='+UNIT,
                        '--on-active='+str(minutes)+'min', '--timer-property=AccuracySec=1s',
                        '--', sys.executable, str(Path(__file__).resolve()), 'resume', token], check=True, timeout=5)
    except Exception:
        if previous == 'false':
            client('-df')
        raise
    temporary = STATE/'snooze.tmp'
    temporary.write_text(json.dumps({'token': token, 'until': time.time()+minutes*60}))
    temporary.chmod(0o600)
    temporary.replace(STATE/'snooze.json')


def resume(token=None):
    path = STATE/'snooze.json'
    if token:
        if not path.exists() or json.loads(path.read_text()).get('token') != token:
            return
        path.unlink()
    else:
        cancel_timer()
    client('-df')


def monitor():
    import gi
    gi.require_version('Gio', '2.0')
    from gi.repository import Gio, GLib, GLibUnix
    runtime = Path(os.environ.get('XDG_RUNTIME_DIR', str(STATE)))
    runtime.mkdir(parents=True, exist_ok=True, mode=0o700)
    lock = (runtime/'anto-notifications.lock').open('w')
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        return
    db = database()
    control = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    bus_id = control.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'GetId', None, None, Gio.DBusCallFlags.NONE, 3000, None).unpack()[0]
    pending = {}

    def receive(message):
        if message.get_message_type() == Gio.DBusMessageType.METHOD_CALL:
            if message.get_member() == 'Notify' and message.get_interface() == 'org.freedesktop.Notifications':
                pending[(message.get_sender(), message.get_serial())] = (time.monotonic(), message.get_body().unpack())
        elif message.get_message_type() == Gio.DBusMessageType.METHOD_RETURN:
            item = pending.pop((message.get_destination(), message.get_reply_serial()), None)
            if item and message.get_signature() == 'u':
                store(db, bus_id+message.get_sender(), message.get_body().unpack()[0], item[1])
        return GLib.SOURCE_REMOVE

    def filtered(connection, message, incoming, data):
        if incoming:
            GLib.idle_add(receive, message)
        # Monitors must never answer calls observed between other clients.
        return None if incoming and message.get_message_type() == Gio.DBusMessageType.METHOD_CALL else message

    flags = Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
    connection = Gio.DBusConnection.new_for_address_sync(os.environ['DBUS_SESSION_BUS_ADDRESS'], flags, None, None)
    connection.add_filter(filtered, None)
    rules = ["type='method_call',interface='org.freedesktop.Notifications',member='Notify'",
             "type='method_return',sender='org.freedesktop.Notifications'"]
    connection.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus.Monitoring', 'BecomeMonitor', GLib.Variant('(asu)', (rules, 0)), None, Gio.DBusCallFlags.NONE, 3000, None)
    loop = GLib.MainLoop()
    connection.connect('closed', lambda *args: loop.quit())

    def dnd_changed(conn, sender, path, interface, name, params, data):
        if not params.unpack()[1] and (STATE/'snooze.json').exists():
            cancel_timer()

    control.signal_subscribe('org.erikreider.swaync.cc', 'org.erikreider.swaync.cc', 'SubscribeV2', None, None, Gio.DBusSignalFlags.NONE, dnd_changed, None)

    def expire_pending():
        cutoff = time.monotonic()-15
        for key in list(pending):
            if pending[key][0] < cutoff:
                del pending[key]
        return GLib.SOURCE_CONTINUE

    GLib.timeout_add_seconds(30, expire_pending)
    for sig in (signal.SIGTERM, signal.SIGINT):
        GLibUnix.signal_add(GLib.PRIORITY_DEFAULT, sig, lambda: (loop.quit(), False)[1])
    print('Notification archive ready', flush=True)
    loop.run()
    db.close()
    connection.close_sync(None)


def main(args):
    os.umask(0o077)
    action = args[0] if args else 'monitor'
    if action == 'monitor':
        monitor()
    elif action == 'history':
        db = database()
        db.row_factory = sqlite3.Row
        print(json.dumps([dict(row) for row in db.execute('SELECT time,app,summary,body,urgency FROM history ORDER BY time DESC LIMIT 500')], ensure_ascii=False))
    elif action == 'history-clear':
        db = database()
        db.execute('DELETE FROM history')
        db.commit()
    elif action == 'snooze' and len(args) == 2:
        snooze(int(args[1]))
    elif action == 'resume':
        resume(args[1] if len(args) == 2 else None)
    elif action == 'toggle':
        cancel_timer()
        print(client('-d'))
    else:
        raise ValueError('Operazione notifiche non valida')


if __name__ == '__main__':
    try:
        main(sys.argv[1:])
    except Exception as error:
        print(str(error), file=sys.stderr)
        sys.exit(1)
