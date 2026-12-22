#!/usr/bin/env python3
"""Разовый запуск odial 0.3.0 • HN7306EA • PixArt 093A:3034.
Python 3.11+, x86_64. Сам odial всегда работает от обычного пользователя.
Запускает лишь команду --check, пока не задан --trial или --volume.
https://github.com/Akay7/odial/releases/tag/v0.3.0
"""
import argparse
import hashlib
import io
import os
from pathlib import Path
import platform
import re
import select
import signal
import subprocess as sp
import sys
import tarfile
import tempfile
import time
import tomllib
import urllib.request

STEM = 'odial-0.3.0-x86_64-linux'
URL = f'https://github.com/Akay7/odial/releases/download/v0.3.0/{STEM}.tar.gz'
SHA256 = 'b4bcc000574913af4d1ca996dd393441abb14533ba8f90894e13513a78c3accd'
SIZE = 10817521
NAME = 'ASCP1A03:00 093A:3034 Touchpad'
LAYOUTS = {'first':(246,246,524,492,905,358), 'base':(250,250,586,573,919,364),
           'scaled':(244,244,572,559,896,355)}
FIELDS = ('icon_width','icon_height','center_x','center_y','diameter','button_diameter')
KW = 'org.kde.KWin'
IFACE = 'org.kde.KWin.InputDevice'

def need(ok, msg):
    if not ok:
        raise ValueError(msg)

def binary(work, archive):
    if archive:
        source=Path(archive).open('rb')
    else:
        print('Скачивание релиза odial v0.3.0 с GitHub (10,8 МБ).', flush=True)
        source=urllib.request.urlopen(URL,timeout=25)
    with source:
        data=source.read(SIZE+1)
    need(len(data)==SIZE and hashlib.sha256(data).hexdigest()==SHA256,
         'Размер или SHA-256 архива отличается от опубликованного релиза. Запуск отменён.')
    exe=work/'odial'
    with tarfile.open(fileobj=io.BytesIO(data),mode='r:gz') as tar:
        member=tar.getmember(f'{STEM}/target/release/odial')
        need(member.isfile() and 0<member.size<64*1024*1024,'Неверный формат бинарного файла.')
        with tar.extractfile(member) as f:
            blob=f.read()
        need(len(blob)==member.size and blob[:4]==b'\x7fELF','Неверный файл odial.')
        exe.write_bytes(blob)
        exe.chmod(0o700)
    return exe

def profile(layout,volume):
    geometry='\n'.join(f'{k} = {v}.0' for k,v in zip(FIELDS,LAYOUTS[layout]))
    actions=[]
    for field,key,msg in [('clockwise','KEY_VOLUMEUP','CW +'),('counterclockwise','KEY_VOLUMEDOWN','CCW -'),('press','KEY_MUTE','CENTER')]:
        act=f'keys = ["{key}"]' if volume else f'command = "echo {msg}"'
        actions.append(field+' = { '+act+' }')
    return f'''[layout]
{geometry}
[settings]
activation_time = 1.0
swipe = false
idle_timeout = 30.0
hide_after = 4.0
[[default.function]]
title = "Dial"
threshold = 30.0
'''+'\n'.join(actions)+'\n'

def find_pad(root=Path('/sys/class/input')):
    opts=[]
    for entry in root.glob('event[0-9]*'):
        try:
            dev=entry/'device'
            name=(dev/'name').read_text().strip()
        except OSError:
            continue
        if name.endswith('Touchpad') and name.startswith(('ASUE','ELAN','ASUP','ASUF','ASCE','ASCF','ASCP')) and not name.startswith(('ELAN9008','ELAN9009')):
            opts.append((entry.name,name,dev))
    need(len(opts)==1 and opts[0][1]==NAME,'Не удалось однозначно определить тачпад 093A:3034.')
    ev,_,dev=opts[0]
    parent=(dev/'device').resolve(strict=True)
    need(re.fullmatch(r'0018:093A:3034\.[0-9A-Fa-f]+',parent.name),'Другая ветка HID.')
    return ev,parent

def check_dark(parent):
    hdir=parent/'hidraw'
    if hdir.exists():
        for h in hdir.iterdir():
            need(re.fullmatch('hidraw[0-9]+',h.name),'Неожиданное имя hidraw.')
            need(not os.access('/dev/'+h.name,os.R_OK|os.W_OK),
                 'У пользователя уже есть доступ к hidraw этого тачпада. Чтобы исключить запись в подсветку, проба отменена.')

def command(*argv):
    return sp.check_output(argv,timeout=3,text=True).strip()

def kwin(ev,restore=False):
    key='/org/kde/KWin/InputDevice/'+ev
    args=('/usr/bin/busctl','--user','--timeout=2s')
    if restore:
        command(*args,'set-property',KW,key,IFACE,'enabled','b','true')
    val=command(*args,'get-property',KW,key,IFACE,'enabled')
    need(val in ('b true','b false'),'Не удалось проверить состояние тачпада в KWin.')
    return val=='b true'

def active():
    session=os.getenv('XDG_SESSION_ID') or 'auto'
    need(re.fullmatch('[a-zA-Z0-9_-]+',session) and not session.startswith('-'),'Неверный ID сеанса.')
    out=command('/usr/bin/loginctl','show-session',session,'-p','Active','-p','LockedHint','-p','User','-p','Type','-p','Seat')
    p=dict(line.split('=',1) for line in out.splitlines() if '=' in line)
    return all(p.get(k)==v for k,v in [('Active','yes'),('LockedHint','no'),('User',str(os.getuid())),('Type','wayland'),('Seat','seat0')])

# Единственный привилегированный фрагмент. Опция --trial или --volume.
# Никаких путей из профиля или архива. ACL меняются на открытых дескрипторах
# проверенных символьных устройств. Копии ACL в памяти до возврата исходных прав.
GUARD=r"""
import fcntl, os, re, select, signal, stat, struct, subprocess as sp, sys
for sig in (signal.SIGINT,signal.SIGHUP,signal.SIGTERM):
    signal.signal(sig,signal.SIG_IGN)
uid=int(os.environ['SUDO_UID'])
ev=sys.argv[1]
if uid<=0 or not re.fullmatch('event[0-9]+',ev): sys.exit('Недопустимый пользователь или устройство.')
def node(path,major,minor=None):
    f=os.open(path,os.O_NOFOLLOW|os.O_NONBLOCK|os.O_RDONLY)
    s=os.fstat(f)
    if not stat.S_ISCHR(s.st_mode) or os.major(s.st_rdev)!=major or (minor is not None and os.minor(s.st_rdev)!=minor):
        sys.exit('Неожиданный тип устройства.')
    return f
event=node('/dev/input/'+ev,13)
if (struct.unpack('HHHH',fcntl.ioctl(event,0x80084502,bytes(8)))[:3]!=(24,0x093a,0x3034)
    or fcntl.ioctl(event,0x80804506,bytes(128)).split(b'\0')[0]!=b'ASCP1A03:00 093A:3034 Touchpad'):
    sys.exit('Идентификаторы не совпали.')
ui=node('/dev/uinput',10,223)
def run(f,args,input=None):
    return sp.check_output(args+['/proc/self/fd/'+str(f)],input=input,pass_fds=(f,),
                           env={'LC_ALL':'C','PATH':'/usr/bin:/bin'},timeout=2)
def snapshot(f):
    return run(f,['/usr/bin/getfacl','-cpnE'])
def modify(acl,perms):
    entries=[row.split(b':') for row in acl.splitlines() if row]
    who=str(uid).encode()
    prior=next((x for x in entries if x[:2]==[b'user',who]),None)
    mask=next((x for x in entries if x[0]==b'mask'),None)
    # Не открывать другим пользователям права, уже ограниченные маской.
    if mask and not set(perms)<=set(mask[2]):
        sys.exit('ACL содержит ограничивающую маску. Не меняю её.')
    if prior and set(perms)<=set(prior[2]): return None
    if prior: sys.exit('Уже задан специальный ACL для этого пользователя. Не меняю его.')
    return (['-n'] if mask else []) + ['-m','u:%s:%s'%(uid,perms.decode())]
jobs=[]
for f,perms in ((event,b'r'),(ui,b'rw')):
    old=snapshot(f)
    change=modify(old,perms)
    if change: jobs.append((f,old,change))
undo=[]
try:
    for f,old,change in jobs:
        undo.append((f,old))
        run(f,['/usr/bin/setfacl',*change])
    print('READY',flush=True)
    select.select([sys.stdin],[],[],2.0)
finally:
    failed=False
    for f,old in reversed(undo):
        try:
            run(f,['/usr/bin/setfacl','--set-file=-'],old)
            if snapshot(f)!=old: failed=True
        except Exception as error:
            failed=True
            print('Ошибка восстановления ACL',error,file=sys.stderr)
    if failed: sys.exit('ПРОВЕРЬ ACL для /dev/input/'+ev+' и /dev/uinput.')
"""

def launch(cmd,env,ev,parent):
    need(active() and kwin(ev),'Требуется активный разблокированный сеанс Wayland с включённым тачпадом.')
    check_dark(parent)
    need(Path('/dev/uinput').exists(),'Не найден /dev/uinput. Для этого запуска нужен модуль uinput (sudo modprobe uinput).')
    direct=os.access('/dev/input/'+ev,os.R_OK) and os.access('/dev/uinput',os.R_OK|os.W_OK)
    if not direct:
        need(all(Path('/usr/bin/'+x).is_file() for x in ('getfacl','setfacl','sudo')),
             'Для временного доступа нужны sudo и пакет acl (sudo apt install acl).')
        print('Понадобится sudo. На время открытия устройств твой пользователь получит')
        print('доступ к событию тачпада (чтение) и uinput (эмуляция ввода).')
        print('В это короткое время доступ есть и у других процессов твоего пользователя.')
        sp.run(['/usr/bin/sudo','-v'],check=True)
    need(find_pad()==(ev,parent) and active() and kwin(ev),'Состояние сеанса или тачпада изменилось.')
    check_dark(parent)
    p=g=None
    ok=False
    try:
        try:
            if not direct:
                g=sp.Popen(['/usr/bin/sudo','-n','--','/usr/bin/python3','-I','-S','-c',GUARD,ev],
                           stdin=sp.PIPE,stdout=sp.PIPE)
                need(select.select([g.stdout],[],[],10)[0] and g.stdout.readline().strip()==b'READY',
                     'Не удалось дать временный доступ.')
            p=sp.Popen(cmd,env=env,stdin=sp.DEVNULL,start_new_session=True)
            until=time.monotonic()+1.4
            wanted={'/dev/input/'+ev,'/dev/uinput'}
            while p.poll() is None and time.monotonic()<until:
                try:
                    names={os.readlink(f) for f in Path(f'/proc/{p.pid}/fd').iterdir()}
                    if wanted<=names: break
                except (PermissionError,FileNotFoundError):
                    pass
                time.sleep(.025)
        finally:
            if g:
                try:
                    g.stdin.close()
                except BrokenPipeError:
                    pass
                if g.wait(timeout=12)!=0:
                    raise ValueError('Помощник не подтвердил возврат прав. Проверь ACL устройств.')
                print('Помощник завершился, исходные ACL проверены.')
        need(p.poll() is None,'odial завершился при старте. См. сообщение выше.')
        ok=True
        return p
    finally:
        if not ok and p and p.poll() is None:
            p.terminate()
            p.wait(timeout=32)

def trial(cmd,env,volume):
    ev,parent=find_pad()
    marker=Path(os.environ.get('XDG_STATE_HOME') or Path.home()/'.local/state')/'odial/pointer-held'
    runtime=Path(os.environ['XDG_RUNTIME_DIR'])
    need(not any(path.exists() for path in (marker,runtime/'odial-active-window.js',runtime/'odial-display.sock')),
         'Найдены файлы запущенного или прерванного odial. Сначала проверь его состояние.')
    need('b false'==command('/usr/bin/busctl','--user','call','org.freedesktop.DBus','/org/freedesktop/DBus',
                            'org.freedesktop.DBus','NameHasOwner','s','org.odial.Daemon'),'odial уже работает.')
    print('Будет запущен odial на 45 секунд без установки и автозагрузки.')
    print('KWin временно отключает указатель при работе с кольцом. Ctrl+C завершает пробу.')
    if volume:
        print('Поворот меняет системную громкость, касание центра переключает звук. Изменения останутся.')
    else:
        print('Только метки CW +, CCW - и CENTER в терминале. Громкость не меняется.')
    need(input('Для запуска нажми Enter, для отмены — Ctrl+C. ')=='' , 'Отмена.')
    p=None
    try:
        p=launch(cmd,env,ev,parent)
        print('После ready удерживай верхний правый значок 1,5 с. Убери палец.')
        print('После dial on поверни кольцо в обе стороны и коснись центра.',flush=True)
        until=time.monotonic()+45
        while p.poll() is None and time.monotonic()<until:
            time.sleep(.55)
            if not active():
                print('Сеанс больше не активен или заблокирован. Завершаю пробу.')
                break
        if p.poll() is not None:
            raise ValueError(f'odial завершился раньше срока. Код {p.returncode}.')
    finally:
        for sig in (signal.SIGINT,signal.SIGHUP,signal.SIGTERM):
            signal.signal(sig,signal.SIG_IGN)
        try:
            if p and p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=32)
                except sp.TimeoutExpired:
                    print('odial не ответил на SIGTERM, завершаю процесс теста.')
                    p.kill()
                    p.wait(timeout=3)
        finally:
            if p or marker.exists():
                print('Проверяю состояние тачпада в KWin.')
                need(find_pad()==(ev,parent),'Тачпад переподключён. Проверь его в настройках KDE.')
                if not kwin(ev):
                    need(kwin(ev,True),'Включи тачпад через Параметры системы → Мышь и сенсорная панель.')
                print('KWin подтверждает, что тачпад включён.')

def main():
    parser=argparse.ArgumentParser(description='odial 0.3.0 на PX13. По умолчанию только --check.')
    group=parser.add_mutually_exclusive_group()
    group.add_argument('--trial',action='store_true',help='45 секунд с выводом жестов в терминал')
    group.add_argument('--volume',action='store_true',help='45 секунд с реальной регулировкой громкости')
    parser.add_argument('--layout',choices=list(LAYOUTS),default='first')
    parser.add_argument('--archive',help='локальный архив релиза вместо скачивания')
    args=parser.parse_args()
    need(os.geteuid()!=0,'Запускай от своего пользователя без sudo.')
    need(sys.platform=='linux' and platform.machine()=='x86_64','Требуется Linux x86_64.')
    need(tuple(map(int,os.confstr('CS_GNU_LIBC_VERSION').split()[1].split('.'))) >= (2,39),'Нужна glibc >= 2.39.')
    for sig in (signal.SIGHUP,signal.SIGTERM):
        signal.signal(sig,signal.default_int_handler)
    with tempfile.TemporaryDirectory(prefix='.px13-trial-',dir=Path.home()) as tmp:
        work=Path(tmp)
        exe=binary(work,args.archive)
        cfg=work/'trial.toml'
        content=profile(args.layout,args.volume)
        tomllib.loads(content)
        cfg.write_text(content,encoding='utf-8')
        print('Архив проверен. Разметка',args.layout,LAYOUTS[args.layout],flush=True)
        env=dict(os.environ,PATH='/usr/bin:/bin',ODIAL_LOG='odial=info')
        cmd=[str(exe),'--config',str(cfg)]
        sp.run(cmd+['--check'],check=True,timeout=8,env=env)
        if args.trial or args.volume:
            trial(cmd,env,args.volume)

if __name__=='__main__':
    try:
        main()
    except (KeyboardInterrupt,EOFError):
        sys.exit('Проба остановлена.')
    except sp.TimeoutExpired:
        sys.exit("Команда не ответила вовремя. Проверь состояние тачпада и ACL.")
    except (ValueError,KeyError,OSError,tarfile.TarError,sp.SubprocessError) as error:
        sys.exit(f'Проверка остановлена. {error}')
