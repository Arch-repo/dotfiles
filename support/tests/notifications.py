#!/usr/bin/python3
"""Typed D-Bus integration, persistence, replacement, retention and timed DND."""
from pathlib import Path
import importlib.util
import json
import os
import select
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
HELPER = ROOT/'support/compat/notifications.py'

if '--server' in sys.argv:
    from gi.repository import Gio, GLib
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    xml = '''<node><interface name="org.freedesktop.Notifications"><method name="Notify"><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/><arg type="a{sv}" direction="in"/><arg type="i" direction="in"/><arg type="u" direction="out"/></method></interface></node>'''
    counter = [0]
    def notified(conn, sender, path, interface, name, params, invocation):
        replacement = params.unpack()[1]
        if not replacement:
            counter[0] += 1
        invocation.return_value(GLib.Variant('(u)', (replacement or counter[0],)))
    bus.register_object('/org/freedesktop/Notifications', Gio.DBusNodeInfo.new_for_xml(xml).interfaces[0], notified, None, None)
    Gio.bus_own_name_on_connection(bus, 'org.freedesktop.Notifications', Gio.BusNameOwnerFlags.NONE, None, None)
    print('ready', flush=True)
    GLib.MainLoop().run()
    sys.exit(0)


def ready(process):
    assert select.select([process.stdout], [], [], 5)[0], 'Service startup timed out'
    line = process.stdout.readline()
    assert line.strip(), process.stderr.read()


with tempfile.TemporaryDirectory(prefix='anto-notifications-test-') as temporary:
    folder = Path(temporary)
    os.environ.update(XDG_DATA_HOME=str(folder/'data'), XDG_STATE_HOME=str(folder/'state'), XDG_RUNTIME_DIR=str(folder/'runtime'))
    spec = importlib.util.spec_from_file_location('notifications', HELPER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    server = subprocess.Popen([sys.executable, __file__, '--server'], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    archive = None
    try:
        ready(server)
        archive = subprocess.Popen([sys.executable, str(HELPER), 'monitor'], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        ready(archive)
        from gi.repository import Gio, GLib
        bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        def notify(title, body='', replacement=0, transient=False):
            params = GLib.Variant('(susssasa{sv}i)', ('Fixture', replacement, '', title, body, [], {'transient': GLib.Variant('b', transient), 'urgency': GLib.Variant('y', 2)}, -1))
            return bus.call_sync('org.freedesktop.Notifications', '/org/freedesktop/Notifications', 'org.freedesktop.Notifications', 'Notify', params, None, Gio.DBusCallFlags.NONE, 3000, None).unpack()[0]
        ident = notify('Prima', '<b>Ciao</b>\nSeconda riga\tè Unicode')
        notify('Aggiornata', '<b>Corpo</b> completo', replacement=ident)
        notify('Transitoria', transient=True)
        deadline = time.monotonic()+3
        records = []
        while time.monotonic() < deadline:
            records = json.loads(subprocess.check_output([sys.executable, str(HELPER), 'history'], text=True))
            if len(records) == 1 and records[0]['summary'] == 'Aggiornata':
                break
            time.sleep(.05)
        assert len(records) == 1 and records[0]['summary'] == 'Aggiornata', records
        assert records[0]['body'] == 'Corpo completo' and records[0]['urgency'] == 2, records
        assert (module.DATA/'history.sqlite3').stat().st_mode & 0o777 == 0o600
        archive.terminate(); archive.wait(timeout=3)
        diagnostic = archive.stderr.read()
        assert not diagnostic, diagnostic
        # The records survive the monitor process, with bounded size and age.
        db = module.database()
        args = ['App', 0, '', 'Title', 'Body', [], {}, -1]
        for i in range(510):
            module.store(db, 'fixture', i, args)
        assert db.execute('SELECT COUNT(*) FROM history').fetchone()[0] == 500
        db.execute('UPDATE history SET time=0'); db.commit(); module.prune(db); db.commit()
        assert db.execute('SELECT COUNT(*) FROM history').fetchone()[0] == 0
        db.close()
        # Test timer arguments and token safety without changing the real session.
        commands = folder/'bin'; commands.mkdir()
        mock = commands/'mock'
        mock.write_text('''#!/usr/bin/python3
from pathlib import Path
import json,sys,os
p=Path(os.environ['MOCK_STATE']);a=sys.argv[1:];name=Path(sys.argv[0]).name
with p.with_suffix('.log').open('a') as log:log.write(json.dumps([name,*a])+'\\n')
if name=='swaync-client':
 state=p.read_text() if p.exists() else 'false'
 if '-dn' in a:state='true'
 if '-df' in a:state='false'
 if '-d' in a:state='false' if state=='true' else 'true'
 p.write_text(state);print(state)
''')
        mock.chmod(0o700)
        for name in ('swaync-client', 'systemctl', 'systemd-run'):
            (commands/name).symlink_to(mock)
        os.environ.update(PATH=str(commands)+':'+os.environ['PATH'], MOCK_STATE=str(folder/'dnd'))
        module.snooze(30)
        state = json.loads((module.STATE/'snooze.json').read_text())
        assert (folder/'dnd').read_text() == 'true'
        module.resume('wrong-token')
        assert (folder/'dnd').read_text() == 'true'
        module.resume(state['token'])
        assert (folder/'dnd').read_text() == 'false'
        module.snooze(60)
        module.main(['toggle'])
        assert not (module.STATE/'snooze.json').exists()
        log = (folder/'dnd.log').read_text()
        assert '--on-active=30min' in log and '--on-active=60min' in log
        try:
            module.snooze(999)
            raise AssertionError('Invalid duration accepted')
        except ValueError:
            pass
        print('PASS: typed notifications, replacement, transient exclusion, persistence, permissions, retention, timer, token, cancellation')
    finally:
        for process in (archive, server):
            if process and process.poll() is None:
                process.terminate(); process.wait(timeout=3)
