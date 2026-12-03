#!/usr/bin/python3
"""Native notification protocol and visible island integration on a private bus."""
from pathlib import Path
import json
import os
import hashlib
import sqlite3
import subprocess
import time
import sys
if '--focus-window' in sys.argv:
    import gi
    gi.require_version('Gtk','4.0')
    from gi.repository import Gtk
    app=Gtk.Application(application_id='com.anto426.Bar.TestFocus')
    def activated(app):
        window=Gtk.ApplicationWindow(application=app,title='Bar focus probe')
        window.set_default_size(320,200)
        entry=Gtk.Entry(placeholder_text='Keyboard fixture')
        entry.connect('changed',lambda entry:Path(os.environ['ANTO_BAR_OUTPUT'],'focus-entry.txt').write_text(entry.get_text()))
        Path(os.environ['ANTO_BAR_OUTPUT'],'focus-entry.txt').write_text('')
        window.set_child(entry)
        window.present()
        entry.grab_focus()
    app.connect('activate',activated)
    app.run([sys.argv[0]])
    sys.exit(0)
from gi.repository import Gio, GLib

ROOT=Path(__file__).resolve().parents[3]
OUTPUT=Path(os.environ['ANTO_BAR_OUTPUT']);OUTPUT.mkdir(parents=True,exist_ok=True)
INTERFACE='org.freedesktop.Notifications';PATH='/org/freedesktop/Notifications'
CONTROL='org.anto426.Bar';CONTROL_PATH='/org/anto426/Bar'
flags=Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT|Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION
bus=Gio.DBusConnection.new_for_address_sync(os.environ['DBUS_SESSION_BUS_ADDRESS'],flags,None,None)
other=Gio.DBusConnection.new_for_address_sync(os.environ['DBUS_SESSION_BUS_ADDRESS'],flags,None,None)
context=GLib.MainContext.default();events=[];report={'passed':False,'binary_sha256':hashlib.sha256((ROOT/'build/anto-bar').read_bytes()).hexdigest()}
process=None
focus_process=None

def wait(predicate, seconds=3):
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        while context.pending():context.iteration(False)
        if predicate():return
        time.sleep(.02)
    raise AssertionError('Timed out: '+str(predicate))

def call(name, signature=None, values=(), *, conn=bus, interface=CONTROL, path=CONTROL_PATH, destination=CONTROL):
    result=conn.call_sync(destination,path,interface,name,GLib.Variant(signature,values) if signature else None,None,Gio.DBusCallFlags.NONE,3000,None)
    return result.unpack()

def notify(title, body='Fixture body', replaces=0, urgency=1, timeout=0, transient=False, actions=(),conn=bus):
    hints={'urgency':GLib.Variant('y',urgency),'transient':GLib.Variant('b',transient)}
    return call('Notify','(susssasa{sv}i)',('Island fixture',replaces,'dialog-information-symbolic',title,body,list(actions),hints,timeout),conn=conn,interface=INTERFACE,path=PATH,destination=INTERFACE)[0]

def snapshot():return json.loads(call('Snapshot')[0])

def capture(name):
    subprocess.run(['grim',str(OUTPUT/name)],check=True,timeout=3)

def click(x,y):
    monitor=json.loads(subprocess.check_output(['hyprctl','-j','monitors'],text=True))[0]
    width=round(monitor['width']/monitor['scale']);height=round(monitor['height']/monitor['scale'])
    subprocess.run([str(ROOT/'build/widget-pointer-fixture'),str(x),str(y),str(width),str(height)],check=True)

def keyboard(text):
    # Minimal v1 wire description of the public wlr virtual-keyboard protocol.
    # The fixture injects real Wayland keys, independent of the user's keyboard.
    scratch=OUTPUT/'input-fixture';scratch.mkdir(exist_ok=True)
    xml=scratch/'keyboard.xml'
    xml.write_text('<protocol name="virtual_keyboard_unstable_v1"><interface name="zwp_virtual_keyboard_v1" version="1"><request name="keymap"><arg name="format" type="uint"/><arg name="fd" type="fd"/><arg name="size" type="uint"/></request><request name="key"><arg name="time" type="uint"/><arg name="key" type="uint"/><arg name="state" type="uint"/></request><request name="modifiers"><arg name="mods_depressed" type="uint"/><arg name="mods_latched" type="uint"/><arg name="mods_locked" type="uint"/><arg name="group" type="uint"/></request><request name="destroy" type="destructor"/></interface><interface name="zwp_virtual_keyboard_manager_v1" version="1"><request name="create_virtual_keyboard"><arg name="seat" type="object" interface="wl_seat"/><arg name="id" type="new_id" interface="zwp_virtual_keyboard_v1"/></request><request name="destroy" type="destructor"/></interface></protocol>')
    source=scratch/'keyboard.c'
    source.write_text('#define _GNU_SOURCE\n#include "keyboard.h"\n#include <wayland-client.h>\n#include <xkbcommon/xkbcommon.h>\n#include <sys/mman.h>\n#include <unistd.h>\n#include <string.h>\n#include <stdlib.h>\n#include <time.h>\nstatic struct wl_seat *seat;\nstatic struct zwp_virtual_keyboard_manager_v1 *manager;\nstatic void global(void*d,struct wl_registry*r,uint32_t name,const char*i,uint32_t v){\n(void)d;(void)v;\nif(!strcmp(i,"wl_seat"))seat=wl_registry_bind(r,name,&wl_seat_interface,1);\nif(!strcmp(i,"zwp_virtual_keyboard_manager_v1"))manager=wl_registry_bind(r,name,&zwp_virtual_keyboard_manager_v1_interface,1);\n}\nstatic void removed(void*d,struct wl_registry*r,uint32_t n){(void)d;(void)r;(void)n;}\nint main(int argc,char**argv){\nif(argc!=2)return 2;struct wl_display*d=wl_display_connect(NULL);if(!d)return 3;\nstruct wl_registry*r=wl_display_get_registry(d);struct wl_registry_listener l={global,removed};wl_registry_add_listener(r,&l,NULL);wl_display_roundtrip(d);if(!seat||!manager)return 4;\nstruct xkb_context*c=xkb_context_new(0);struct xkb_rule_names names={.layout="us"};struct xkb_keymap*k=xkb_keymap_new_from_names(c,&names,0);struct xkb_state*s=xkb_state_new(k);char*map=xkb_keymap_get_as_string(k,XKB_KEYMAP_FORMAT_TEXT_V1);size_t len=strlen(map)+1;int fd=memfd_create("bar-test-keymap",MFD_CLOEXEC);ftruncate(fd,len);write(fd,map,len);\nstruct zwp_virtual_keyboard_v1*keyboard=zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(manager,seat);zwp_virtual_keyboard_v1_keymap(keyboard,1,fd,len);zwp_virtual_keyboard_v1_modifiers(keyboard,0,0,0,0);wl_display_roundtrip(d);close(fd);free(map);\nstruct timespec now;clock_gettime(CLOCK_MONOTONIC,&now);uint32_t ms=now.tv_sec*1000+now.tv_nsec/1000000;\nfor(const char*p=argv[1];*p;p++){uint32_t target=*p==\'\\n\'?0xff0d:(unsigned char)*p;uint32_t code=0;for(uint32_t j=xkb_keymap_min_keycode(k);j<=xkb_keymap_max_keycode(k);j++){uint32_t sym=xkb_state_key_get_one_sym(s,j);if(sym==target){code=j-8;break;}}if(!code)return 5;zwp_virtual_keyboard_v1_key(keyboard,ms++,code,1);zwp_virtual_keyboard_v1_key(keyboard,ms++,code,0);wl_display_roundtrip(d);usleep(3000);}\nzwp_virtual_keyboard_v1_destroy(keyboard);wl_proxy_destroy((struct wl_proxy*)manager);wl_display_roundtrip(d);wl_registry_destroy(r);wl_display_disconnect(d);xkb_state_unref(s);xkb_keymap_unref(k);xkb_context_unref(c);return 0;\n}\n')
    binary=scratch/'keyboard'
    if not binary.exists() or source.stat().st_mtime > binary.stat().st_mtime:
        subprocess.run(['wayland-scanner','client-header',str(xml),str(scratch/'keyboard.h')],check=True)
        subprocess.run(['wayland-scanner','private-code',str(xml),str(scratch/'protocol.c')],check=True)
        flags=subprocess.check_output(['pkg-config','--cflags','--libs','wayland-client','xkbcommon'],text=True).split()
        subprocess.run(['cc',str(source),str(scratch/'protocol.c'),'-o',str(binary),*flags],check=True)
    subprocess.run([str(binary),text],check=True,timeout=4)

def layers():
    value=json.loads(subprocess.check_output(['hyprctl','-j','layers'],text=True))
    return [layer for monitor in value.values() for level in monitor.get('levels',{}).values() for layer in level]

def start():
    global process
    process=subprocess.Popen([str(ROOT/'build/anto-bar')],stdout=log,stderr=log)
    def ready():
        if process.poll() is not None:raise AssertionError('Bar exited during startup')
        try:return call('Snapshot')
        except GLib.Error:return False
    wait(ready,6)
    time.sleep(.8)

def stop():
    global process
    if process and process.poll() is None:
        subprocess.run([str(ROOT/'build/anto-bar'),'quit'],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=4)
        process.wait(timeout=4)
    process=None

if os.environ.get('ANTO_BAR_KEYBOARD_ONLY'):
    with (OUTPUT/'keyboard.log').open('w') as log:
        focus_process=subprocess.Popen([sys.executable,__file__,'--focus-window'],stdout=log,stderr=log)
        try:
            wait(lambda:(OUTPUT/'focus-entry.txt').exists())
            time.sleep(.5)
            keyboard('keyboard test')
            time.sleep(.2);capture('keyboard-selftest.png')
            assert (OUTPUT/'focus-entry.txt').read_text()=='keyboard test',(OUTPUT/'focus-entry.txt').read_text()
            report={'passed':True,'keyboard_injector':True}
            (OUTPUT/'report.json').write_text(json.dumps(report))
            print(json.dumps(report))
        finally:
            focus_process.terminate();focus_process.wait(timeout=3)
    sys.exit(0)

bus.signal_subscribe(INTERFACE,INTERFACE,None,PATH,None,Gio.DBusSignalFlags.NONE,lambda conn,sender,path,iface,name,params,data:events.append((name,*params.unpack())),None)
with (OUTPUT/'bar.log').open('w') as log:
    try:
        start()
        focus_process=subprocess.Popen([sys.executable,__file__,'--focus-window'],stdout=log,stderr=log)
        time.sleep(.6)
        focus_before=json.loads(subprocess.check_output(['hyprctl','-j','activewindow'],text=True))
        assert focus_before.get('title')=='Bar focus probe',focus_before
        keyboard('keyboard test')
        wait(lambda:(OUTPUT/'focus-entry.txt').read_text()=='keyboard test')
        report['keyboard_injector_verified']=True
        monitors=json.loads(subprocess.check_output(['hyprctl','-j','monitors'],text=True))
        assert monitors[0]['reserved'][1]>=60,monitors
        report['reserved_top']=monitors[0]['reserved'][1]
        initial=layers();capsules=[x for x in initial if x['namespace'].startswith('anto426-bar') or x['namespace'].startswith('anto426-island')]
        report['layers']=[{k:x.get(k) for k in ['namespace','x','y','w','h','keyboardinteractivity']} for x in initial]
        capture('compact.png')
        caps=call('GetCapabilities',interface=INTERFACE,path=PATH,destination=INTERFACE)[0]
        assert {'actions','body','persistence','inline-reply'} <= set(caps),caps
        report['capabilities']=caps
        first=notify('Prima notifica','<b>Ciao</b>\nSeconda riga è Unicode')
        replacement=notify('Aggiornata','<b>Corpo</b> completo',replaces=first)
        assert first==replacement
        forged=notify('Altro mittente',replaces=first,conn=other)
        assert forged!=first
        call('CloseNotification','(u)',(first,),conn=other,interface=INTERFACE,path=PATH,destination=INTERFACE)
        assert snapshot()['count']==2,snapshot()
        call('CloseNotification','(u)',(first,),interface=INTERFACE,path=PATH,destination=INTERFACE)
        wait(lambda:('NotificationClosed',first,3) in events)
        report['replacement_and_sender_ownership']=True
        call('CloseAllNotifications')
        expiry=notify('Scadenza',timeout=200)
        wait(lambda:('NotificationClosed',expiry,1) in events)
        critical=notify('Critica persistente',urgency=2,timeout=-1)
        time.sleep(.4);assert snapshot()['count']==1,snapshot()
        call('CloseNotification','(u)',(critical,))
        wait(lambda:('NotificationClosed',critical,2) in events)
        report['expiry_and_close_reasons']=True
        call('SetDnd','(b)',(True,))
        quiet=notify('Silenziosa in cronologia')
        time.sleep(.5)
        island=[x for x in layers() if 'island' in x['namespace']][0]
        assert island['h']<=50,island
        assert snapshot()['dnd'] and snapshot()['count']==1
        call('Snooze','(u)',(30,));state=snapshot()
        assert state['dnd'] and 1750 < state['until']-time.time() < 1805,state
        try:call('Snooze','(u)',(7,));raise AssertionError('Invalid snooze accepted')
        except GLib.Error:pass
        call('SetDnd','(b)',(False,));assert not snapshot()['dnd'] and snapshot()['until']==0
        call('CloseAllNotifications')
        report['dnd_and_snooze']=True
        transient=notify('Non salvare',transient=True)
        database=Path(os.environ['XDG_DATA_HOME'])/'anto426/notifications/history.sqlite3'
        assert database.stat().st_mode&0o777==0o600
        with sqlite3.connect(database) as db:
            rows=db.execute('SELECT summary,body FROM history').fetchall()
        assert not any(x[0]=='Non salvare' for x in rows)
        assert ('Aggiornata','Corpo completo') in rows,rows
        report['archive_private_transient_markup']=True
        call('CloseAllNotifications')
        action=notify('Notifica interattiva','Un avviso dentro la Dynamic Island, con azioni native.',actions=['open','Apri'])
        time.sleep(.6);capture('notification.png')
        focus_after=json.loads(subprocess.check_output(['hyprctl','-j','activewindow'],text=True))
        assert focus_after.get('address')==focus_before['address'],focus_after
        report['banner_preserves_keyboard_focus']=True
        # Fixed geometry is intentionally read from the compositor after morphing.
        island=[x for x in layers() if 'island' in x['namespace']][0]
        report['toast_geometry']={k:island[k] for k in ['x','y','w','h']}
        click(island['x']+island['w']//2,island['y']+146)
        wait(lambda:('ActionInvoked',action,'open') in events)
        wait(lambda:('NotificationClosed',action,2) in events)
        report['real_action_click']=True
        reply=notify('Risposta diretta','Una risposta senza lasciare la finestra.',actions=['inline-reply','Rispondi'])
        time.sleep(.6);capture('reply.png')
        island=[x for x in layers() if 'island' in x['namespace']][0]
        click(island['x']+140,island['y']+146)
        time.sleep(.15)
        click(island['x']+140,island['y']+146)
        keyboard('risposta test')
        time.sleep(.2);capture('reply-typed.png')
        keyboard('\n')
        wait(lambda:('NotificationReplied',reply,'risposta test') in events)
        report['real_inline_reply']=True
        call('SetVisibility','(b)',(True,));time.sleep(.6);capture('history.png')
        report['center_geometry']=[{k:x[k] for k in ['x','y','w','h']} for x in layers() if 'island' in x['namespace']]
        if int(os.environ.get('ANTO_BAR_HOLD','0')):time.sleep(int(os.environ['ANTO_BAR_HOLD']))
        before=snapshot()['archived'];call('Snooze','(u)',(30,));until=snapshot()['until']
        stop();start();after=snapshot()
        assert after['archived']>=before-1 and after['count']==0,(before,after)
        assert after['dnd'] and after['until']==until,after
        call('SetDnd','(b)',(False,));report['dnd_survives_restart']=True
        call('SetVisibility','(b)',(True,));time.sleep(.5);capture('history-restored.png')
        report['archive_survives_restart']=True
        call('ClearArchive');assert snapshot()['archived']==0
        with sqlite3.connect(database) as db:assert db.execute('SELECT count(*) FROM history').fetchone()[0]==0
        report['clear_archive']=True
        report['passed']=True
    finally:
        stop()
        if focus_process and focus_process.poll() is None:
            focus_process.terminate();focus_process.wait(timeout=3)
        report['signals']=events
        (OUTPUT/'report.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
print(json.dumps(report,ensure_ascii=False))
