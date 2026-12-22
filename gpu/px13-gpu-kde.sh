#!/bin/bash
# ASUS ProArt PX13 HN7306EA. Привязка лимита GFX к профилю питания на 3 часа, без установки.
# bash px13-gpu-kde.sh [start|status|auto]
set -eu
action=${1:-start}
usage() {
    echo 'bash px13-gpu-kde.sh [start|status|auto]'
    echo 'start   Следить за профилем 3 ч. Без аргументов запускается тот же режим.'
    echo '        power-saver 1500 МГц, balanced 2000 МГц, performance auto.'
    echo 'status  посмотреть настройки без sudo'
    echo 'auto    завершить пробу и проверить штатные границы 600–2900 МГц'
    echo 'При отключении внешнего питания проба завершается. Терминал можно закрыть.'
}
if (( $# > 1 )); then usage; exit 2; fi
prefix=()
case "$action" in
    start|auto) if (( EUID != 0 )); then prefix=(/usr/bin/sudo --); fi ;;
    status) ;;
    -h|--help|help) usage; exit 0 ;;
    *) usage; exit 2 ;;
esac
# Единожды передаём уже прочитанный код. Служба не использует файлы в домашней папке.
"${prefix[@]}" /usr/bin/python3 -I -S -c '
import sys
SOURCE = sys.stdin.read()
exec(compile(SOURCE, "px13-gpu-kde.sh", "exec"))
' "$action" <<'PY'
import fcntl, json, math, os, re, socket, subprocess, sys, tempfile, time
from pathlib import Path

DEV = Path('/sys/bus/pci/devices/0000:c4:00.0')
AC = Path('/sys/class/power_supply/AC0/online')
PM = DEV / 'power_dpm_force_performance_level'
OD = DEV / 'pp_od_clk_voltage'
UNIT = 'px13-hn7306ea-gfx.service'
DESC = 'PX13 HN7306EA temporary GFX limit v1'
RUN = Path('/run')
PYTHON = '/usr/bin/python3'
SYSTEMCTL = '/usr/bin/systemctl'
LAUNCH = '/usr/bin/systemd-run'
CAPS = {'power-saver': 1500, 'balanced': 2000, 'performance': 0}
LIMITS = (1500, 2000)
BUS = 'org.freedesktop.UPower.PowerProfiles'
OBJECT = '/org/freedesktop/UPower/PowerProfiles'
BUSCTL = '/usr/bin/busctl'
DEFAULT = ('auto', 600, 2900)
SECONDS = 3 * 3600
os.umask(0o077)

def require(condition, message):
    if not condition:
        raise RuntimeError(message)

def read(path):
    return path.read_text(encoding='ascii').strip()

def put(path, text):
    # Ровно одна запись на операцию sysfs.
    data = (text + '\n').encode('ascii')
    with path.open('wb', buffering=0) as f:
        require(f.write(data) == len(data), 'Неполная запись в ' + path.name)

def identify():
    ids = tuple(read(DEV / name).lower() for name in
                ('vendor','device','subsystem_vendor','subsystem_device'))
    require(ids == ('0x1002','0x1586','0x1043','0x1714') and
            (DEV / 'driver').resolve().name == 'amdgpu',
            'Устройство не совпало с GPU этого PX13.')

def state():
    od = ''.join(read(OD).lower().split())
    match = re.fullmatch(r'od_sclk:0:(\d+)mhz1:(\d+)mhzod_range:sclk:600mhz2900mhz', od)
    require(match, 'Неожиданная таблица OD_SCLK или OD_RANGE.')
    return (read(PM), int(match[1]), int(match[2]))

def fmt(s):
    return f'{s[0]}  {s[1]}–{s[2]} МГц'

def need_default():
    s = state()
    require(s == DEFAULT, f'Ожидался auto 600–2900 МГц. Сейчас {fmt(s)}. Новый лимит не применён.')

def boot():
    return time.clock_gettime(time.CLOCK_BOOTTIME)

def restore(cap):
    identify()
    s = state()
    if s == DEFAULT:
        return
    require(s[0] in ('manual','auto') and s[1] == 600 and s[2] in (cap, 2900),
            'Границы или профиль изменены извне, оставляю их без изменений. ' + fmt(s))
    try:
        if s[0] != 'manual':
            put(PM,'manual')
        require(read(PM) == 'manual', 'Не подтверждён manual при сбросе.')
        put(OD,'r')
        put(OD,'c')
        require(state() == ('manual',600,2900), 'Не подтверждён сброс OD_SCLK.')
    finally:
        put(PM,'auto')
    need_default()

def prop(name, optional=False):
    reply = subprocess.run([BUSCTL,'--system','--auto-start=no','--timeout=2s',
                            '--json=short','get-property',BUS,OBJECT,BUS,name],
                           capture_output=True,text=True,timeout=3)
    if optional and reply.returncode:
        return None
    require(reply.returncode == 0, 'Не удалось прочитать профиль через D-Bus. ' + reply.stderr.strip())
    return json.loads(reply.stdout)['data']

def profile():
    name = prop('ActiveProfile')
    require(isinstance(name,str) and name in CAPS, 'Неизвестный профиль питания.')
    return name

def check_other_action():
    # Только чтение. Некоторые версии не предоставляют ActionsInfo.
    def value(field):
        return field.get('data') if isinstance(field,dict) else field
    for item in (prop('ActionsInfo',optional=True) or []):
        if isinstance(item,dict) and value(item.get('Action')) == 'amdgpu_dpm':
            require(not value(item.get('Enabled')),
                    'Включено управление amdgpu_dpm. Проверь powerprofilesctl list-actions. Не меняю GPU.')

def notify(deadline, current, ready):
    addr = os.environ['NOTIFY_SOCKET']
    if addr.startswith('@'):
        addr = '\0' + addr[1:]
    msg = ('READY=1\n' if ready else '') + f'STATUS=PX13 KDE {current} until {int(deadline)}'
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
        sock.connect(addr)
        sock.sendall(msg.encode('ascii'))

def revert(folder):
    # Второй путь возврата, если основной процесс завершился до блока finally.
    for cap in LIMITS:
        marker = folder / f'armed-{cap}'
        if marker.exists():
            restore(cap)
            marker.unlink()
            print('PX13 auto 600–2900 МГц подтверждён.',flush=True)

def apply_profile(folder, current):
    cap = CAPS[current]
    revert(folder)
    need_default()
    if not cap:
        return
    require(read(AC) == '1', 'Нет внешнего питания.')
    (folder / f'armed-{cap}').touch(exist_ok=False,mode=0o600)
    put(PM,'manual')
    require(state() == ('manual',600,2900), 'Не подтверждены исходные границы manual.')
    put(OD, f's 1 {cap}')
    put(OD, 'c')
    require(state() == ('manual',600,cap), 'Драйвер не подтвердил лимит.')

def worker(phase, folder):
    if phase == 'finish':
        revert(folder)
        return
    identify()
    need_default()
    require(read(AC) == '1', 'Нет внешнего питания.')
    deadline = boot() + SECONDS
    previous = None
    expected = DEFAULT
    try:
        # Не продлеваем срок при смене профиля. При внешнем изменении DPM
        # прекращаем пробу вместо постоянной перезаписи чужих настроек.
        while boot() < deadline and read(AC) == '1':
            require(state() == expected, 'Режим AMDGPU изменён извне.')
            current = profile()
            if current != previous:
                check_other_action()
                if boot() >= deadline or read(AC) != '1':
                    break
                require(state() == expected,'Настройки GPU изменились во время проверки профиля.')
                apply_profile(folder,current)
                expected = DEFAULT if not CAPS[current] else ('manual',600,CAPS[current])
                if read(AC) != '1':
                    break
                notify(deadline,current,previous is None)
                print('Профиль',current,'AMDGPU',fmt(expected),flush=True)
                previous = current
            time.sleep(max(0,min(3, deadline - boot())))
    finally:
        revert(folder)

def info():
    out = subprocess.run([SYSTEMCTL,'--system','--no-pager','show',UNIT,
                          '--property=LoadState,ActiveState,Transient,Description,StatusText'],
                         text=True, capture_output=True, timeout=6)
    props = dict(line.split('=',1) for line in out.stdout.splitlines() if '=' in line)
    if props.get('LoadState') == 'not-found':
        return {}
    require(out.returncode == 0 and props.get('LoadState') == 'loaded',
            out.stderr.strip() or 'Не удалось прочитать состояние systemd.')
    require(props.get('Transient') == 'yes' and props.get('Description') == DESC,
            'Служба с таким именем создана другой программой, не меняю её.')
    return props

def stop_old():
    props = info()
    if not props:
        return
    if props.get('ActiveState') not in ('inactive','failed'):
        result = subprocess.run([SYSTEMCTL,'--system','--no-pager','stop',UNIT])
        if result.returncode:
            require(not info(), 'Не удалось остановить временную службу.')
    for _ in range(30):
        if not info():
            need_default()
            return
        time.sleep(0.1)
    raise RuntimeError('Старая служба ещё не выгружена. Проверь status.')

def show():
    s = state()
    print('AMDGPU   ' + fmt(s))
    print('Питание  ' + ('внешнее' if read(AC) == '1' else 'аккумулятор'))
    sensors = list(DEV.glob('hwmon/hwmon*/freq1_input'))
    if len(sensors) == 1:
        try:
            print(f'GFX      {int(read(sensors[0]))/1e6:.0f} МГц сейчас')
        except (ValueError,OSError):
            pass
    props = info()
    if not props:
        print('Временная служба не запущена.')
        if s != DEFAULT:
            print('Внимание, штатный режим не подтверждён.')
        return
    when = re.fullmatch(r'PX13(?: KDE ([a-z-]+))? until (\d+)', props.get('StatusText',''))
    if when and props.get('ActiveState') == 'active':
        left = max(0, math.ceil((int(when[2])-boot())/60))
        print('Профиль  ' + (when[1] or 'работает прежний скрипт с ручным выбором'))
        print(f'До завершения пробы примерно {left} мин.')
    else:
        print('Состояние службы', props.get('ActiveState','?'))

def launch():
    # Временная закрытая копия в /run, за её удаление отвечает systemd.
    # Путь генерирует root. Пользовательские каталоги не участвуют.
    folder = Path(tempfile.mkdtemp(prefix='px13-gfx-',dir=RUN))
    program = folder / 'guard.py'
    program.write_text(SOURCE,encoding='utf-8')
    args = [LAUNCH,'--system','--quiet','--collect','--unit='+UNIT,
            '--description='+DESC,'--service-type=notify',
            '-p','TimeoutStartSec=15s','-p','TimeoutStopSec=15s',
            '-p','RuntimeMaxSec=3h5min','-p','Restart=no','-p','NoNewPrivileges=yes',
            '-p','RuntimeDirectory='+folder.name,'-p','RuntimeDirectoryMode=0700',
            '-p',f'ExecStopPost={PYTHON} -I -S {program} finish kde',
            '--',PYTHON,'-I','-S',str(program),'hold','kde']
    result = subprocess.run(args)
    if result.returncode:
        # Не удаляем файлы в случае незавершённого старта — они нужны для сброса.
        if not info() and not any(folder.glob('armed-*')):
            program.unlink(missing_ok=True)
            if folder.exists():
                folder.rmdir()
        raise RuntimeError('Служба не подтвердила запуск. Проверь status и журнал.')
    props = info()
    m = re.fullmatch(r'PX13 KDE ([a-z-]+) until [0-9]+',props.get('StatusText',''))
    if not m or props.get('ActiveState') != 'active' or m[1] not in CAPS:
        stop_old()
        raise RuntimeError('Служба не сообщила активный профиль.')
    cap = CAPS[m[1]]
    if state() != (('manual',600,cap) if cap else DEFAULT):
        stop_old()
        raise RuntimeError('Лимит не подтверждён. Проверь status.')

def main():
    action = sys.argv[1]
    if action in ('hold','finish'):
        worker(action,Path(__file__).parent)
        return
    identify()
    if action == 'status':
        show()
        return
    require(action in ('start','auto') and os.geteuid()==0,'Нужен sudo для смены режима.')
    # Один управляющий вызов за раз. Служба и её финализатор эту блокировку не берут.
    with (RUN/'px13-hn7306ea-gfx.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if action == 'start':
            require(read(AC)=='1','Подключи внешнее питание. На батарее лимит не включён.')
            profile()
            check_other_action()
        stop_old()
        s = state()
        if action == 'auto' and s[0] in ('auto','manual') and s[1]==600 and s[2] in LIMITS:
            # Явный auto также позволяет снять оставшийся после сбоя знакомый лимит.
            restore(s[2])
        need_default()
        if action == 'start':
            launch()
        show()
        if action == 'start':
            print('Терминал можно закрыть. При отключении питания проба закончится.')
            print('Остановить привязку и вернуть auto   bash px13-gpu-kde.sh auto')

try:
    main()
except (OSError,ValueError,RuntimeError,subprocess.SubprocessError,KeyError) as err:
    print('PX13 —',err,file=sys.stderr)
    if sys.argv[1] not in ('status','hold','finish'):
        print('Проверь bash px13-gpu-kde.sh status. Журнал — sudo journalctl -b -u '+UNIT+' -n 25',file=sys.stderr)
        print('Если возврат в auto не удаётся, сохрани работу и перезагрузи ноутбук.',file=sys.stderr)
    sys.exit(1)
PY
