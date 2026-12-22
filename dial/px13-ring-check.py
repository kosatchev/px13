#!/usr/bin/env python3
"""ASUS ProArt PX13 HN7306EA • PixArt 093A:3034
Примерка трёх разметок на одних касаниях. Только чтение, без установки,
без захвата устройства и доступа к hidraw. Python 3.11+ на Linux x86_64.
Правила одной функции описаны в https://github.com/Akay7/odial/blob/v0.3.0/src/dial.rs
"""
import math
import os
from pathlib import Path
import re
import select
import struct
import subprocess
import sys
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

def midpoint(pts):
    return tuple(round(median(p[i] for p in pts)) for i in (1, 2))

def motion(pts, center):
    angles = [math.atan2(y - center[1], x - center[0]) for _, x, y in pts]
    delta = [math.degrees(math.remainder(b-a, math.tau)) for a, b in zip(angles, angles[1:])]
    return sum(delta), max(map(abs, delta), default=0)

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
        print("90 секунд на 9 касаний. Веди одним пальцем, без щелчков. Курсор может двигаться.")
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

# Геометрия уже измеренного варианта. Ничего не загружаем из домашнего каталога.
PERSONAL = (246, 246, 524, 492, 905, 358)

def collect(fd, axes, end):
    tracker = Tracker(axes[0], axes[6])
    trace = []
    print("Старайся касаться как обычно. Ничего специально не компенсируй.")
    for i in range(9):
        hold = i < 5
        if hold:
            text = "Коснись центра кольца на полсекунды и полностью убери палец."
        else:
            pos = ("12", "3", "6", "9")[i-5]
            direction = "ПО" if i % 2 else "ПРОТИВ"
            text = f"Начни на {pos} ч. Один круг {direction} часовой стрелки. Убери палец."
        print(f"{i+1}/9  {text}", flush=True)
        while True:
            result = tracker.feed(EVENT.unpack(read_exact(fd, EVENT.size, end)))
            if result is None:
                continue
            pts, duration, bad = result
            if bad:
                print("Убери все пальцы, повтори одним.",flush=True)
                continue
            if hold:
                xy = midpoint(pts)
                if (duration < .22 or xy[0] > axes[2]*.38 or xy[1] > axes[8]*.54
                        or max(math.dist(xy,p[1:]) for p in pts) > 160):
                    print("Коснись ещё раз без движения и убери палец.",flush=True)
                    continue
            else:
                center = tuple(median(v) for v in zip(*(midpoint(t) for t in trace[:5])))
                deg, jump = motion(pts, center)
                if (len(pts) < 18 or not 285 <= (deg if i%2 else -deg) <= 460 or jump > 85):
                    print(f"Получилось {deg:+.0f}°. Повтори этот круг без отрыва.",flush=True)
                    continue
            trace.append(pts)
            break
    return trace

def segment_distance(a, b):
    # Минимальное расстояние от центра координат до отрезка траектории.
    dx,dy = b[0]-a[0], b[1]-a[1]
    sq = dx*dx+dy*dy
    t = max(0.,min(1.,-(a[0]*dx+a[1]*dy)/sq)) if sq else 0.
    return math.hypot(a[0]+t*dx,a[1]+t*dy)

def simulate(layout, pts):
    # При включённом кольце с одной функцией, без меню и без системных задержек.
    _,_,cx,cy,d,b = layout
    xy = [(x-cx,y-cy) for _,x,y in pts]
    first = math.hypot(*xy[0])
    if first > d / 2:
        return "мимо",0,0
    isbutton = first < b/2
    mode = "центр" if isbutton else "кольцо"
    last = xy[0]
    pos = neg = 0
    total = 0.
    for point in xy[1:]:
        if isbutton:
            if math.hypot(*point) <= b/2 * 1.15:
                continue
            isbutton = False
            last = point
            mode = "сдвиг"
        if segment_distance(last,point) >= b/2 * .85:
            angle = math.degrees(math.atan2(point[0],-point[1])-math.atan2(last[0],-last[1]))
            total += (angle + 540.)%360. - 180.
            while abs(total) >= 30.:
                if total>0:
                    pos += 1
                    total -= 30.
                else:
                    neg += 1
                    total += 30.
        last = point
    return mode,pos,neg

def compare(axes,traces):
    rx,ry = axes[5],axes[11]
    if min(rx,ry)<=0:
        raise ValueError("Нет разрешения осей. Сравнение в мм невозможно.")
    sx,sy = axes[2]/4010,axes[8]/2443
    scale=(sx+sy)/2
    scaled = tuple(round(v*m) for v,m in zip(ORIGINAL,(sx,sy,sx,sy,scale,scale)))
    centers = [midpoint(t) for t in traces[:5]]
    mid = tuple(round(median(a)) for a in zip(*centers))
    def mm(a,b):
        return math.hypot((a[0]-b[0])/rx,(a[1]-b[1])/ry)
    spread=max(mm(p,mid) for p in centers)
    print("\nИтог PX13 093A:3034. Оценка жестов без запуска odial")
    print("Касания центра",*centers)
    print(f"Медиана {mid}, максимальное отклонение от неё {spread:.1f} мм.")
    print("Старт по циферблату           12     3     6     9")
    print("Угол вокруг медианы     ", " ".join(f"{motion(t,mid)[0]:+5.0f}" for t in traces[5:]))
    for name,layout in (("Исходная",ORIGINAL),("В масштабе",scaled),("Первая проба",PERSONAL)):
        center = layout[2:4]
        trials=[simulate(layout,t) for t in traces]
        clicks=sum(row[0]=="центр" for row in trials[:5])
        starts=sum(row[0]=="кольцо" for row in trials[5:])
        def fmt(i,t):
            kind,p,n=t
            if kind!="кольцо":
                return kind
            steps=p-n
            reverse=n if i%2==0 else p
            return f"{steps:+d}" + (f"!{reverse}" if reverse else "")
        scores=" ".join(f"{fmt(i,t):>5}" for i,t in enumerate(trials[5:]))
        print(f"{name} {center}".ljust(24),scores)
        print(f"  Центр {clicks}/5, старт на кольце {starts}/4, от медианы до центра профиля {mm(mid,center):.1f} мм.")
    print("Шаг 30°. Полный оборот даёт около 12 шагов. Плюс по часовой, минус против.")
    print("Знак ! отмечает число обратных шагов. Угол и шаги могут различаться на долю шага.")
    print("Если разметки ведут себя одинаково, уточнять центр по этим жестам не требуется.")

def descriptor(event):
    # Дескриптор уже прочитан ядром. Перечисляем только поля Feature 0x0d.
    # Это справка для следующего этапа, не разрешение на запись.
    base = (ROOT/event/"device"/"device").resolve()
    if not re.fullmatch(r"0018:093A:3034\.[0-9A-Fa-f]+", base.name):
        return "ветка не найдена"
    data = (base/"report_descriptor").read_bytes()
    i = 0
    page = width = count = ident = 0
    stack,fields,uses = [],[],[]
    while i < len(data):
        code=data[i]
        i+=1
        length=(0,1,2,4)[code&3]
        if code==254 or i+length>len(data):
            return "неизвестный формат"
        val=int.from_bytes(data[i:i+length],"little")
        i+=length
        kind=code & 252
        if kind==4: page=val
        elif kind==116: width=val
        elif kind==148: count=val
        elif kind==132: ident=val
        elif kind==164: stack.append((page,width,count,ident))
        elif kind==180:
            if not stack: return "неполный стек"
            page,width,count,ident=stack.pop()
        elif kind==8: uses.append(val)
        if code&12==0:
            if kind==176 and ident==13:
                usages=",".join(f"{u:02x}" for u in uses[:4]) or "?"
                fields.append(f"page={page:04x} usage={usages} {count}×{width} бит flags={val:02x}")
            uses=[]
    return " / ".join(fields) if fields else "не найден"

def main():
    if os.geteuid()==0 or len(sys.argv)>1:
        raise ValueError("Запусти без sudo и без параметров.")
    if sys.version_info<(3,11) or sys.platform!="linux" or EVENT.size!=24:
        raise ValueError("Нужен 64-битный Linux с Python 3.11 или новее.")
    event=find_pad()
    print(f"PX13 · {NAME} · /dev/input/{event}")
    print("Только чтение. Обычная обработка касаний остаётся включённой.")
    axes,trace=probe(event)
    compare(axes,trace)
    try:
        extra=descriptor(event)
    except OSError:
        extra="нет доступа через sysfs"
    print("HID Feature 0x0D —", extra)

if __name__=="__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("\nЗамер отменён.")
    except (OSError,ValueError,struct.error) as error:
        sys.exit(f"Проверка остановлена. {error}")
