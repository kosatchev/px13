"""Ограниченная по времени проба asus-dialpad-driver 2.7.0 на KDE Wayland."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess as sp
import sys
import tempfile

SHA = "3ba5aa1991af296b8fcada7c6ecc0cf45325a722808a96141c6f8e1b7e0c2bf6"

# Передаём три открытых дескриптора. Права файлов и группы остаются прежними.
OPENER = r"""
import os, socket, stat
from pathlib import Path
def node(path, dev, flags):
    fd = os.open(path, flags | os.O_NOFOLLOW | os.O_NONBLOCK)
    st = os.fstat(fd)
    if not stat.S_ISCHR(st.st_mode) or st.st_rdev != os.makedev(*map(int,dev.split(':'))):
        raise SystemExit('Устройство изменилось')
    return fd

ev, = [e for e in Path('/sys/class/input').glob('event*')
       if (e/'device/name').read_text().strip() == 'ASCP1A03:00 093A:3034 Touchpad']
parent = (ev/'device/device').resolve()
if not parent.name.startswith('0018:093A:3034.'):
    raise SystemExit('Неизвестный контроллер')
hid, = (parent/'hidraw').glob('hidraw*')
fds = [node('/dev/input/'+ev.name, (ev/'dev').read_text(), os.O_RDONLY),
       node('/dev/'+hid.name, (hid/'dev').read_text(), os.O_RDWR),
       node('/dev/uinput', '10:223', os.O_WRONLY)]
os.set_blocking(fds[0], True)
socket.send_fds(socket.socket(fileno=0), [ev.name.encode()], fds)
"""


def prepare(source, work):
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != SHA:
        raise ValueError("Нужен оригинальный dialpad.py из v2.7.0")
    code = data.decode().replace("\r\n", "\n")

    def replace(start, end, value):
        nonlocal code
        a = code.index(start)
        b = code.index(end, a)
        code = code[:a] + value + "\n" + code[b:]

    # Один профиль. Не читаем клавиатуру, активные окна и системную шину I2C.
    replace("# Is the hidraw node", "# Config\n", """
event, hid, ui = map(int, sys.argv[3:6])
if 'event' + touchpad.strip() != sys.argv[6] or not hidraw_path:
    sys.exit('Не совпал тачпад')
touchpad = touchpad.strip()
keyboard = None
""")
    replace("fd_t = open(", "d_t = Device", "fd_t = os.fdopen(event, 'rb')")
    replace("def send_value_to_touchpad(value):", "def initialize_virtual_device", """
def send_value_to_touchpad(value):
    if not send_value_to_touchpad_via_hidraw(value):
        log.error("HID command failed")
    else:
        log.info("HID command %s OK", value)
""")
    code = code.replace('open(hidraw_path, "rb+", buffering=0)',
                        'os.fdopen(os.dup(hid), "rb+", buffering=0)')
    code = code.replace("dev.create_uinput_device()", "dev.create_uinput_device(os.fdopen(ui,'wb',0))")
    code = code.replace('"/tmp/dialpad.sock"', 'os.path.abspath("trial.sock")')
    replace("    t = threading.Thread(target=check_gnome_layout)", "    # Start the touchpad listener",
            '    app_specific_shortcuts = app_shortcuts["none"]\n    multi_app_mode = False')
    replace("def set_touchpad_prop_send_events(value):", "\n\ndef ",
            "def set_touchpad_prop_send_events(value):\n    qdbusSetTouchpadEnabled(value)")
    # В штатной версии центр ожидает title, который появляется только после вращения.
    replace("                        if center_button_triggered:\n\n                            if socket_enabled:",
            "                        # Re-enable tap-to-click",
            """                        if center_button_triggered:
                            emulate_shortcuts(app_specific_shortcuts, "center", 0, active_modifiers, duration_held)
                            center_button_triggered = False""")
    code = code.replace('if title:\n                                    send_to_socket({"input": "center"',
                        'if not multi_app_mode:\n                                    send_to_socket({"input": "center"')
    code = code.replace("finger_detected = True", "finger_detected = True\n                        last_angle = None")
    compile(code, "dialpad.py", "exec")
    (work/"dialpad.py").write_text(code)
    (work/"layouts").mkdir()
    shutil.copyfile(Path(__file__).with_name("px13_volume.py"), work/"layouts/px13_volume.py")
    (work/"config").mkdir()
    (work/"config/dialpad_dev").write_text("[main]\nenabled=1\nactivation_time=1\ndefault_treshold=45\ndisable_due_inactivity_time=30\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if os.getuid() == 0:
        sys.exit("Запускай от обычного пользователя")
    with tempfile.TemporaryDirectory(prefix="px13-volume-") as folder:
        prepare(args.source, Path(folder))
        import libevdev, pyinotify
        from pywayland.client import Display
        from xkbcommon import xkb
        if args.check:
            print("Код и зависимости проверены без открытия устройств")
            return
        if os.getenv("XDG_SESSION_TYPE") != "wayland" or not shutil.which("qdbus6"):
            sys.exit("Нужны KDE Wayland и qdbus6")
        print("sudo откроет Touchpad, hidraw подсветки и uinput для медиаклавиш.")
        sp.run(["sudo", "-v"], check=True)
        rx, tx = socket.socketpair()
        with rx, tx:
            sp.run(["sudo", "-n", "/usr/bin/python3", "-IS", "-c", OPENER], stdin=tx, check=True)
            rx.settimeout(3)
            event, fds, _, _ = socket.recv_fds(rx, 32, 3)
        path = "/org/kde/KWin/InputDevice/" + event.decode()
        bus = ["busctl", "--user", "--timeout=3s"]
        prop = ["org.kde.KWin", path, "org.kde.KWin.InputDevice", "enabled"]
        def enabled():
            return sp.check_output(bus + ["get-property"] + prop, text=True).strip()
        if len(fds) != 3 or enabled() != "b true":
            sys.exit("Проверь состояние тачпада в KWin")
        print("Проба 90 с. Кольцо включится само. Дождись Listening to touchpad events.")
        print("Проверь свет, центр (~0,3 с) дважды, повороты в обе стороны и выключение удержанием правого верхнего угла 1–2 с.")
        print("Для остановки нажми Ctrl+C.")
        cmd = [sys.executable, "-s", "dialpad.py", "px13_volume", "config", *map(str,fds), event.decode()]
        proc = sp.Popen(cmd, cwd=folder, pass_fds=fds, start_new_session=True)
        for fd in fds:
            os.close(fd)
        try:
            proc.wait(timeout=90)
            sys.exit("Драйвер завершился досрочно")
        except (sp.TimeoutExpired, KeyboardInterrupt):
            pass
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=4)
            except sp.TimeoutExpired:
                proc.kill()
                proc.wait()
            if enabled() == "b false":
                sp.run(bus + ["set-property"] + prop + ["b", "true"], check=True)
            print("Проба завершена. KWin enabled =", enabled())


if __name__ == "__main__":
    signal.signal(signal.SIGHUP, signal.default_int_handler)
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    main()
