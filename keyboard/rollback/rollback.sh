#!/bin/bash
set -euo pipefail
export PATH=/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C
unset DPKG_ROOT DPKG_ADMINDIR MODPROBE_OPTIONS
k=7.0.0-56-generic
pkg=px13-driver
base=/lib/modules/$k
stock=$base/kernel/drivers/platform/x86/asus-wmi.ko.zst
override=$base/updates/px13/asus-wmi.ko
digest=6c24be806c5aa51df6ed8a20d862ec79ee53ef0dd4341c94a2224a532312f1c5
mode=${1:---check}
fail() { echo "Остановлено. $*" >&2; exit 1; }
usage() { echo "bash rollback.sh [--check | --rollback | --repair-initramfs]"; exit 2; }
(( $# <= 1 )) || usage
case "$mode" in --check|--rollback|--repair-initramfs) ;; *) usage ;; esac

read_state() {
    local info rc
    if info=$(dpkg-query -W -f='${db:Status-Status} ${Version}' "$pkg" 2>&1); then
        state=${info%% *}
        version=${info#* }
        if [[ $state == config-files ]]; then state=not-installed; fi
    else
        rc=$?
        [[ $rc == 1 && $info == *"no packages found matching $pkg" ]] || fail "$info"
        state=not-installed
        version=-
    fi
}

check_stock() {
    [[ -f $stock && ! -L $stock ]] || fail "Отсутствует штатный файл $stock"
    echo "$digest  $stock" | sha256sum --check --status - || fail "Изменился штатный модуль. Проверьте пакет linux-modules-$k."
}

verify() {
    check_stock
    [[ ! -e $override && ! -L $override ]] || fail "Остался $override. Проверьте владельца через dpkg -S."
    local chosen
    chosen=$(modinfo -k "$k" -n asus_wmi) || fail "Не удалось прочитать индекс модулей."
    [[ $chosen -ef $stock ]] || fail "Индекс выбирает $chosen. Проверьте другие модули ASUS и индекс."
    echo "Штатный модуль на диске проверен и выбран для $k."
    if [[ -e /sys/module/asus_wmi/parameters/px13_pwm ]]; then
        echo "В памяти ещё работает версия PX13. Нужна перезагрузка."
    fi
}

read_state
echo "$pkg  $state  $version"
check_stock
if [[ $state != not-installed && $version != 0.1.0-3 ]]; then
    fail "Этот комплект предназначен только для версии 0.1.0-3."
fi
packages=("$pkg")
if [[ $state != not-installed ]]; then
    if ui=$(dpkg-query -W -f='${db:Status-Status} ${Version}' px13-keyboard 2>&1); then
        case "$ui" in
            "config-files "*|"not-installed "*) ;;
            "installed 0.2.2"|"installed 0.2.3") packages=(px13-keyboard "$pkg") ;;
            *) fail "Неизвестная версия или состояние px13-keyboard: $ui" ;;
        esac
    else
        [[ $? == 1 && $ui == *"no packages found matching px13-keyboard" ]] || fail "$ui"
    fi
    echo "Пакеты для удаления: ${packages[*]}"
fi
if [[ $mode == --check ]]; then
    if [[ $state == not-installed ]]; then
        verify
    else
        echo "Откат удалит общий драйвер и установленный конфигуратор, сохранив профиль. Штатный файл совпадает с резервной копией."
    fi
    exit 0
fi
if [[ $mode == --rollback && $state == not-installed ]]; then
    verify
    echo "Удалять нечего."
    exit 0
fi
(( EUID == 0 )) || fail "Для изменения системы нужны права администратора."
if [[ $mode == --repair-initramfs ]]; then
    [[ $state == not-installed || $state == config-files ]] || fail "Сначала удалите пакет."
    [[ ! -e $override && ! -L $override ]] || fail "Остался модуль PX13."
    depmod -a "$k"
    verify
    update-initramfs -u -k "$k" || fail "Ошибка обновления initramfs. Не перезагружайтесь до устранения ошибки."
else
    dpkg --remove "${packages[@]}" || fail "Ошибка удаления. Проверьте вывод dpkg и initramfs до перезагрузки."
    read_state
    [[ $state == not-installed ]] || fail "Удаление не завершилось."
    verify
fi
echo "Перезагрузите ноутбук вручную и повторите проверку --check."
