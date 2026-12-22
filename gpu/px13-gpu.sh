#!/bin/bash
# ASUS ProArt PX13 HN7306EA. Разовый лимит GFX на 3 часа, без установки.
# bash px13-gpu.sh [daily|quiet|status|auto]
set -eu
action=${1:-daily}
usage() {
    echo 'bash px13-gpu.sh [daily|quiet|status|auto]'
    echo 'daily   2000 МГц на 3 ч (по умолчанию)'
    echo 'quiet   1500 МГц на 3 ч'
    echo 'status  посмотреть настройки без sudo'
    echo 'auto    завершить пробу и проверить штатные границы 600–2900 МГц'
    echo 'При отключении внешнего питания проба завершается. Терминал можно закрыть.'
}
if (( $# > 1 )); then usage; exit 2; fi
prefix=()
case "$action" in
    daily|quiet|auto) if (( EUID != 0 )); then prefix=(/usr/bin/sudo --); fi ;;
    status) ;;
    -h|--help|help) usage; exit 0 ;;
    *) usage; exit 2 ;;
esac
# Единожды передаём уже прочитанный код. Служба не использует файлы в домашней папке.
"${prefix[@]}" /usr/bin/python3 -I -S -c '
import sys
SOURCE = sys.stdin.read()
exec(compile(SOURCE, "px13-gpu.sh", "exec"))
' "$action" <<'PY'
import fcntl, math, os, re, socket, subprocess, sys, tempfile, time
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
CAPS = {'daily': 2000, 'quiet': 1500}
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

def notify(deadline):
    addr = os.environ['NOTIFY_SOCKET']
    if addr.startswith('@'):
        addr = '\0' + addr[1:]
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
        sock.connect(addr)
        sock.sendall(f'READY=1\nSTATUS=PX13 until {int(deadline)}'.encode('ascii'))

def worker(phase, cap, folder):
    # systemd вызывает finish даже после неудачного старта или гибели процесса.
    require(cap in CAPS.values(), 'Недопустимый лимит.')
    marker = folder / 'armed'
    if phase == 'finish':
        if marker.exists():
            restore(cap)
            marker.unlink()
            print('PX13 auto 600–2900 МГц подтверждён.')
        return
    identify()
    need_default()
    require(read(AC) == '1', 'Нет внешнего питания.')
    marker.touch(exist_ok=False, mode=0o600)
    try:
        put(PM,'manual')
        require(state() == ('manual',600,2900), 'Не подтверждены исходные границы manual.')
        put(OD, f's 1 {cap}')
        put(OD, 'c')
        require(state() == ('manual',600,cap), 'Драйвер не подтвердил лимит.')
        require(read(AC) == '1', 'Отключено питание.')
        deadline = boot() + SECONDS
        notify(deadline)
        while True:
            left = deadline - boot()
            if left <= 0 or read(AC) != '1' or state() != ('manual',600,cap):
                break
            time.sleep(min(3, left))
    finally:
        # При исключении и при обычном выходе. После SIGTERM/SIGKILL остаётся ExecStopPost.
        restore(cap)
        marker.unlink()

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
    when = re.fullmatch(r'PX13 until (\d+)', props.get('StatusText',''))
    if when and props.get('ActiveState') == 'active':
        left = max(0, math.ceil((int(when[1])-boot())/60))
        print(f'До возврата в auto примерно {left} мин.')
    else:
        print('Состояние службы', props.get('ActiveState','?'))

def launch(cap):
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
            '-p',f'ExecStopPost={PYTHON} -I -S {program} finish {cap}',
            '--',PYTHON,'-I','-S',str(program),'hold',str(cap)]
    result = subprocess.run(args)
    if result.returncode:
        # Не удаляем файлы в случае незавершённого старта — они нужны для сброса.
        if not info() and not (folder/'armed').exists():
            program.unlink(missing_ok=True)
            if folder.exists():
                folder.rmdir()
        raise RuntimeError('Служба не подтвердила запуск. Проверь status и журнал.')
    props = info()
    if props.get('ActiveState') != 'active' or state() != ('manual',600,cap):
        stop_old()
        raise RuntimeError('Лимит не подтверждён. Проверь status.')

def main():
    action = sys.argv[1]
    if action in ('hold','finish'):
        worker(action,int(sys.argv[2]),Path(__file__).parent)
        return
    identify()
    if action == 'status':
        show()
        return
    require(action in (*CAPS,'auto') and os.geteuid()==0,'Нужен sudo для смены режима.')
    # Один управляющий вызов за раз. Служба и её финализатор эту блокировку не берут.
    with (RUN/'px13-hn7306ea-gfx.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if action in CAPS:
            require(read(AC)=='1','Подключи внешнее питание. На батарее лимит не включён.')
        stop_old()
        s = state()
        if action == 'auto' and s[0] in ('auto','manual') and s[1]==600 and s[2] in CAPS.values():
            # Явный auto также позволяет снять оставшийся после сбоя знакомый лимит.
            restore(s[2])
        need_default()
        if action in CAPS:
            launch(CAPS[action])
        show()
        if action in CAPS:
            print('Терминал можно закрыть. При отключении питания проба закончится.')
            print('Вернуть штатный режим   bash px13-gpu.sh auto')

try:
    main()
except (OSError,ValueError,RuntimeError,subprocess.SubprocessError,KeyError) as err:
    print('PX13 —',err,file=sys.stderr)
    if sys.argv[1] not in ('status','hold','finish'):
        print('Проверь bash px13-gpu.sh status. Журнал — sudo journalctl -b -u '+UNIT+' -n 25',file=sys.stderr)
        print('Если возврат в auto не удаётся, сохрани работу и перезагрузи ноутбук.',file=sys.stderr)
    sys.exit(1)
PY
