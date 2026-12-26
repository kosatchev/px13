// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "protocol.h"

inline QString sessionStatus(Wire::State state,const Settings &saved) {
    using Wire::State;
    switch (state) {
    case State::Waiting: return "Ожидание жеста · тачпад подключён";
    case State::Active:
        if (saved.swipeToActivate)
            return "Кольцо активно · для выхода повторите жест ↙";
        if (saved.exitArea==ExitArea::GestureOnly)
            return QString("Кольцо активно · удерживайте правый верхний угол %1 мс и отпустите").arg(saved.exitDelay());
        return "Кольцо активно · для выхода коротко коснитесь правого верхнего угла";

    case State::Missing: return "Тачпад PX13 недоступен";
    case State::Busy: return "Тачпад занят другим обработчиком";
    case State::LightFailed: return "Подсветка недоступна · попробуйте отключить её";
    case State::KeysFailed: return "Медиаклавиши недоступны · проверьте uinput";
    case State::Inactive: return "Ожидание активного локального сеанса";
    case State::Sleeping: return "Ожидание выхода из сна";
    case State::Locked: return "Экран заблокирован";
    case State::SeatError: return "Не удалось проверить активный сеанс seat0";
    case State::BusError: return "Нет соединения с системной шиной D-Bus";
    case State::LockError: return "logind не сообщил состояние блокировки экрана";
    case State::GuardError: return "Процесс проверки сеанса не отвечает";
    case State::PrivilegeError: return "Ошибка разделения прав службы DialPad";
    case State::Invalid: return "Обработчик отклонил профиль";
    case State::DeviceError: return "Ошибка ввода · повторное подключение";
    default: return "Служба DialPad недоступна";
    }
}
