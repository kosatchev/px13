#!/usr/bin/env python3
"""ASUS ProArt PX13 HN7306EA • PixArt 093A:3034 • проверка раскладки odial 0.3.0.
Python 3.11+, Linux x86_64. Запускать обычным пользователем. --export сохраняет
только локальные заготовки, не устанавливает правила и не запускает драйвер.
https://github.com/Akay7/odial/tree/v0.3.0
https://github.com/asus-linux-drivers/asus-dialpad-driver/blob/v2.7.0/layouts/proartp16.py
"""
import argparse
import math
import os
from pathlib import Path
import re
import select
import struct
import subprocess
import sys
import tempfile
import time
from statistics import median

NAME = "ASCP1A03:00 093A:3034 Touchpad"
ORIGINAL = (250, 250, 586, 573, 919, 364)
FIELDS = ("icon_width", "icon_height", "center_x", "center_y", "diameter", "button_diameter")
EVENT = struct.Struct("@llHHi")
ROOT = Path("/sys/class/input")

# Код помощника передаётся Python буквально. Только этот блок может получить
# sudo. Он проверяет имя и ID через evdev, открывает устройство только на чтение
# и сбрасывает права до чтения событий. Не запрашивает EVIOCGRAB.
READER = r'''
import fcntl, os, re, signal, stat, struct, sys
event = sys.argv[1]
if not re.fullmatch("event[0-9]+", event):
    sys.exit("Некорректное имя устройства.")
fd = os.open("/dev/input/" + event, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
if not stat.S_ISCHR(os.fstat(fd).st_mode):
    sys.exit("Ожидалось символьное устройство.")
if os.geteuid() == 0:
    uid, gid = int(os.environ["SUDO_UID"]), int(os.environ["SUDO_GID"])
    if uid <= 0 or gid < 0:
        sys.exit("Нужен обычный пользователь.")
    os.setgroups([])
    os.setgid(gid)
    os.setuid(uid)
def info(code, n):
    return fcntl.ioctl(fd, 0x80004500 | (n << 16) | code, bytes(n))
if (struct.unpack("HHHH", info(2, 8))[:3] != (0x18, 0x093a, 0x3034)
        or info(6, 128).split(b"\0", 1)[0] != b"ASCP1A03:00 093A:3034 Touchpad"):
    sys.exit("Устройство сменилось. Чтение отменено.")
import select, time
def axis(i):
    return struct.unpack("6i", info(0x40 + i, 24))
if info(0x18, 96)[0x14a // 8] & (1 << (0x14a % 8)):
    sys.exit("Убери пальцы с тачпада и повтори запуск.")
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.alarm(100)
# Сообщения об осях публикуются до первого касания. Далее только evdev
# этого тачпада. Фоновая работа исключена, проверяем жизнеспособность читателя.
out = sys.stdout.buffer
out.write(b"PX13EV01" + struct.pack("12i", *axis(0), *axis(1)))
out.flush()
end = time.monotonic() + 95
poller = select.poll()
poller.register(fd, select.POLLIN)
poller.register(out, 0)
while time.monotonic() < end:
    ready = dict(poller.poll(500))
    if out.fileno() in ready: break
    if fd in ready:
        block = os.read(fd, 24 * 128)
        if not block: break
        try:
            out.write(block)
            out.flush()
        except BrokenPipeError:
            os._exit(0)
'''

def find_pad(root=ROOT):
    devices = []
    for path in root.glob("event*"):
        if not re.fullmatch("event[0-9]+", path.name):
            continue
        dev = path / "device"
        try:
            if (dev / "name").read_text().strip() != NAME:
                continue
            ids = tuple(int((dev / "id" / key).read_text().strip(), 16)
                        for key in ("bustype", "vendor", "product"))
            if ids == (0x18, 0x093a, 0x3034):
                devices.append(path.name)
        except (OSError, ValueError):
            continue
    if len(devices) != 1:
        raise ValueError(f"Нужен ровно один {NAME}. Найдено устройств — {len(devices)}.")
    return devices[0]

def read_exact(fd, size, deadline):
    data = bytearray()
    while len(data) < size:
        wait = deadline - time.monotonic()
        if wait <= 0 or not select.select([fd], [], [], wait)[0]:
            raise TimeoutError("Время ожидания истекло. Можно повторить запуск.")
        chunk = os.read(fd, size - len(data))
        if not chunk:
            raise OSError("Чтение завершилось раньше времени. Проверь сообщение выше.")
        data.extend(chunk)
    return bytes(data)

class Tracker:
    """Одно касание от BTN_TOUCH до отпускания. Ровно одна точка на SYN_REPORT."""
    def __init__(self, x, y):
        self.xy = [x, y]
        self.down = self.bad = self.new = False
        self.points = []
        self.multiple = set()

    def feed(self, ev):
        sec, us, typ, code, value = ev
        if typ == 0 and code == 3:
            raise ValueError("SYN_DROPPED. Потеряны события, повтори замер.")
        if typ == 3 and code in (0, 1):
            self.xy[code] = value
        elif typ == 3 and code == 57 and value >= 0:
            if self.points or self.new:
                self.bad = True
            self.new = True
        elif typ == 1 and code == 330:
            self.down = bool(value)
        elif typ == 1 and code in (333, 334, 335, 328):
            if value:
                self.multiple.add(code)
                self.bad = True
            else:
                self.multiple.discard(code)
        elif (typ, code) == (0, 0):
            self.new = False
            t = sec + us / 1e6
            if self.down:
                self.bad |= bool(self.multiple)
                if not self.points or tuple(self.xy) != self.points[-1][1:]:
                    self.points.append((t, *self.xy))
                if len(self.points) > 16000:
                    raise ValueError("Слишком длинное касание.")
            else:
                points, bad = self.points, self.bad
                self.points, self.bad = [], False
                if points:
                    return (points, t - points[0][0], bad)
        return None

def quantile(values, q):
    v = sorted(values)
    return v[round(q * (len(v) - 1))]

def midpoint(pts):
    return tuple(round(median(p[i] for p in pts)) for i in (1, 2))

def motion(pts, center):
    angles = [math.atan2(y - center[1], x - center[0]) for _, x, y in pts]
    delta = [math.degrees(math.remainder(b-a, math.tau)) for a, b in zip(angles, angles[1:])]
    return sum(delta), max(map(abs, delta), default=0)

def radii(pts, c):
    return [math.hypot(x-c[0], y-c[1]) for _, x, y in pts]

def fit(pts):
    # Независимая оценка центра по почти полному обороту. 3% крайних
    # координат убираем, чтобы единичный выброс не сместил центр.
    return tuple(round((quantile([p[i] for p in pts], .03) +
                        quantile([p[i] for p in pts], .97))/2) for i in (1,2))

def analyze(axes, corner, middle, cw, ccw):
    _, x0, xmax, _, _, rx, _, y0, ymax, _, _, ry = axes
    if x0 != 0 or y0 != 0 or xmax < 400 or ymax < 250:
        raise ValueError("Необычные диапазоны осей. Автоподбор остановлен.")
    if min(rx,ry) > 0 and abs(rx-ry) > max(rx,ry)*.08:
        raise ValueError("У осей разный масштаб. Нужно отдельно проверить форму кольца.")
    # 32 отсчёта/мм на эталоне. При отсутствии разрешения масштаб предварительный.
    scale = ((rx+ry)/64 if min(rx, ry)>0 else min(xmax/4010, ymax/2443))
    if not .2 <= scale <= 8:
        raise ValueError("Неожиданный масштаб координат.")
    mid = midpoint(middle)
    centers = [fit(cw),fit(ccw)]
    c = tuple(round(median(z)) for z in zip(mid, *centers))
    print(f"Центр пальцем {mid}, по окружностям {centers[0]} и {centers[1]}.")
    if max(math.dist(c, p) for p in (mid, *centers)) > 130*scale:
        raise ValueError("Центры не совпали. Повтори круги по одной и той же дорожке.")
    if not (0 < c[0] < xmax*.42 and 0 < c[1] < ymax*.55):
        raise ValueError("Ожидалось кольцо в левой верхней части тачпада.")
    rr = []
    for pts, sign in ((cw, 1), (ccw, -1)):
        net, jump = motion(pts, c)
        r = radii(pts,c)
        print(f"Поворот {net:+.0f}°, радиус по пальцу {median(r):.0f} ед.")
        if (len(pts) < 18 or not 285 <= sign*net <= 850 or jump > 70 or
                quantile(r,.10) < 0.56*median(r) or quantile(r,.90) > 1.50*median(r)):
            raise ValueError("Не получился ровный полный оборот. Веди палец медленнее.")
        rr.append(r)
    if abs(median(rr[0])-median(rr[1])) > .3*max(map(median,rr)):
        raise ValueError("Радиусы оборотов слишком разные.")
    r = median(rr[0]+rr[1])
    if not 155*scale <= r <= 640*scale:
        raise ValueError("Размер кругов выглядит необычно. Нужна ручная проверка.")
    xdist = max(xmax-x for _,x,y in corner)
    ydist = max(y for _,x,y in corner)
    if min(xdist,ydist) < 0 or max(xdist,ydist) > 420*scale:
        raise ValueError("Значок активации должен быть в правом верхнем углу.")
    def matches(layout):
        w,h,cx,cy,d,b = layout
        center = (cx,cy)
        if xdist>w or ydist>h or max(radii(middle,center)) >= b/2:
            return False
        for trace,sign in ((cw,1),(ccw,-1)):
            rad = radii(trace,center)
            deg,jump = motion(trace,center)
            if not (b/2 < rad[0] <= d/2 and quantile(rad,.05)>b/2 and
                    quantile(rad,.90)<=d/2 and deg*sign>=280 and jump<=70):
                return False
        return True
    if matches(ORIGINAL):
        return ORIGINAL
    width, height = (round(max(250*scale,v+28*scale)) for v in (xdist,ydist))
    button = min(182*scale, .65*r, .82*min(quantile(rad,.05) for rad in rr))
    outer = max(459.5*scale, max(max(rad[0],quantile(rad,.92)) for rad in rr)+32*scale)
    proposed = (width,height,*c,math.ceil(2*outer),round(2*button))
    if outer > min(*c,xmax-c[0],ymax-c[1]) or not matches(proposed):
        raise ValueError("Разметка требует ручной проверки. Профиль не сохранён.")
    return proposed

def toml(layout):
    geometry = "\n".join(f"{key} = {value}.0" for key,value in zip(FIELDS,layout))
    return f"""# ASUS ProArt PX13 HN7306EA • PixArt 093A:3034 • odial v0.3.0
# Профиль с одной функцией. Удержание значка включает или выключает кольцо.
# Проверка на машине с odial: odial --check --config ./config.toml
# Пример для локальной проверки. Не перезаписывает настройки автоматически.
[layout]
{geometry}

[settings]
activation_time = 1.0
swipe = false
idle_timeout = 30.0
hide_after = 4.0

[[default.function]]
title = "Громкость"
threshold = 30.0
clockwise = {{ keys = ["KEY_VOLUMEUP"] }}
counterclockwise = {{ keys = ["KEY_VOLUMEDOWN"] }}
press = {{ keys = ["KEY_MUTE"] }}
"""

RULES = """# Add-on for the standard odial v0.3.0 installation and its odial group.
# It still needs the project's /dev/uinput rule. No extra hidraw or I2C rights.
# Do not add a user to the odial group. This only targets the touchpad event.
SUBSYSTEM=="input", KERNEL=="event*", ENV{ID_INPUT_TOUCHPAD}=="1", KERNELS=="0018:093A:3034.*", GROUP="odial", MODE="0640"
"""

def export(layout):
    import tomllib
    data = toml(layout)
    if tomllib.loads(data)["layout"] != dict(zip(FIELDS,layout)):
        raise ValueError("Ошибка проверки TOML.")
    dst = Path(tempfile.mkdtemp(prefix="px13-odial-", dir=Path.cwd()))
    (dst/"config.toml").write_text(data, encoding="utf-8")
    (dst/"71-odial-px13.rules").write_text(RULES, encoding="utf-8")
    print(f"Локальные заготовки odial v0.3.0 сохранены в {dst}")
    print("config.toml — громкость и отключение звука. 71-odial-px13.rules — дополнение")
    print("к штатной установке odial с группой odial и правилом uinput. Доступ к hidraw")
    print("не добавлен. Установка и запуск драйвера не выполнялись.")

def collect(fd, axes, end):
    tracker = Tracker(axes[0],axes[6])
    trace = []
    steps = [
        "Удерживай значок в ПРАВОМ верхнем углу 1,5 с. Убери палец.",
        "Удерживай ЦЕНТР кольца слева вверху 1 с. Убери палец.",
        "Проведи один полный круг ПО часовой стрелке. Убери палец.",
        "Проведи один полный круг ПРОТИВ часовой стрелки. Убери палец."
    ]
    for i, step in enumerate(steps):
        print(f"\n{i+1}/4  {step}",flush=True)
        while True:
            result = tracker.feed(EVENT.unpack(read_exact(fd, EVENT.size,end)))
            if result is None:
                continue
            pts, duration, bad = result
            if bad:
                print("Убери все пальцы. Повтори этот шаг одним пальцем.",flush=True)
                continue
            if i<2:
                if duration < (1.0 if i==0 else .55):
                    print("Слишком коротко. Повтори удержание и убери палец.",flush=True)
                    continue
                x,y = midpoint(pts)
                if (i==0 and (x<axes[2]*.74 or y>axes[8]*.35)) or (
                        i==1 and (x>axes[2]*.42 or y>axes[8]*.55)):
                    print("Касание вне ожидаемой области. Повтори этот шаг.",flush=True)
                    continue
                print(f"Касание ({x}, {y}), {duration:.1f} с.")
            else:
                deg,jump = motion(pts,midpoint(trace[1]))
                if len(pts)<18 or deg*(1 if i==2 else -1)<285 or jump>85:
                    print(f"Поворот {deg:+.0f}°. Повтори этот шаг без отрыва пальца.",flush=True)
                    continue
                print(f"Распознано {deg:+.0f}°.")
            trace.append(pts)
            break
    return trace

def probe(event):
    path = "/dev/input/" + event
    cmd = ["/usr/bin/python3", "-I", "-S", "-c", READER, event]
    if not os.access(path, os.R_OK):
        print("Для открытия только этого устройства на чтение потребуется sudo.")
        print("Помощник сбросит права сразу после открытия. Пароль вводится в sudo.")
        cmd = ["/usr/bin/sudo", "--", *cmd]
    print("Убери пальцы с тачпада. Жди первого шага. Для отмены нажми Ctrl+C.",flush=True)
    p = subprocess.Popen(cmd,stdout=subprocess.PIPE,bufsize=0)
    try:
        fd = p.stdout.fileno()
        if read_exact(fd,8,time.monotonic()+120) != b"PX13EV01":
            raise ValueError("Не удалось прочитать данные помощника. Проверь вывод sudo.")
        axes = struct.unpack("12i", read_exact(fd,48,time.monotonic()+3))
        print(f"X {axes[1]}…{axes[2]}  Y {axes[7]}…{axes[8]}  "
              f"разрешение X/Y {axes[5]}/{axes[11]} ед/мм (0 — нет данных).")
        print("90 секунд на 4 шага. Веди одним пальцем, без щелчков. Курсор может двигаться.")
        return axes, collect(fd,axes,time.monotonic()+90)
    finally:
        p.stdout.close()
        try:
            p.wait(timeout=1.5)
        except subprocess.TimeoutExpired:
            try:
                p.terminate()
                p.wait(timeout=2)
            except (ProcessLookupError,PermissionError,subprocess.TimeoutExpired):
                print("Помощник не ответил на остановку. Ограничение работы после открытия — 100 с.")

def main():
    parser = argparse.ArgumentParser(description="Проверка DialPad PX13, только чтение устройств")
    parser.add_argument("--export",action="store_true",help="Сохранить профиль и пример правила в новой папке здесь")
    args = parser.parse_args()
    if os.geteuid()==0:
        raise ValueError("Запускай скрипт от обычного пользователя без sudo.")
    if sys.version_info < (3,11) or sys.platform!="linux" or EVENT.size != 24:
        raise ValueError("Нужен 64-битный Linux с Python 3.11 или новее.")
    event = find_pad()
    print(f"PX13 · {NAME} · /dev/input/{event}")
    print("Проверка геометрии, без включения подсветки и блокировки тачпада.")
    axes, trace = probe(event)
    print("\nИтог PX13 093A:3034")
    print(f"X {axes[1]}…{axes[2]}  Y {axes[7]}…{axes[8]}  "
          f"разрешение X/Y {axes[5]}/{axes[11]} ед/мм. Значок {midpoint(trace[0])}.")
    layout = analyze(axes,*trace)
    print("Базовая разметка proartp16 подходит для этих жестов." if layout==ORIGINAL else
          "По этим жестам предложена индивидуальная разметка. Это предварительная оценка.")
    print(" ".join(f"{k}={v}" for k,v in zip(FIELDS,layout)))
    if args.export:
        export(layout)
    else:
        print("Ничего не сохранено. Ключ --export сохраняет заготовки после замера.")

if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("\nЗамер отменён.")
    except (OSError,ValueError,struct.error) as error:
        sys.exit(f"Проверка остановлена. {error}")
