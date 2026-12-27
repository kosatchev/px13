// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace px {
inline constexpr char profileConflict[]="Сохранённый профиль GPU изменён извне. Автоматика приостановлена. Перечитайте и примените настройки.";

enum class GpuState { ready, conflict, paused, recovering, sleeping, stopped, error };
struct GpuStatus {
    GpuState state;
    std::string text;
    bool operator==(const GpuStatus &) const = default;
    bool canApply() const {
        return state!=GpuState::recovering && state!=GpuState::sleeping && state!=GpuState::stopped;
    }
    bool canTrial() const { return canApply() && state!=GpuState::conflict; }

    // Code and human-readable detail are replaced together in one rename.
    static constexpr std::pair<GpuState,std::string_view> codes[]={
        {GpuState::ready,"ready"}, {GpuState::conflict,"conflict"}, {GpuState::paused,"paused"},
        {GpuState::recovering,"recovering"}, {GpuState::sleeping,"sleeping"},
        {GpuState::stopped,"stopped"}, {GpuState::error,"error"}
    };
    std::string encode() const {
        for (auto [key,name]:codes)
            if (state==key) return "px13-v1 "+std::string(name)+"\n"+text;
        throw std::logic_error("Неизвестное состояние GPU");
    }
    static GpuStatus decode(const std::string &wire) {
        // Only pre-v1 daemons used a plain, unversioned message.
        if (!wire.empty() && !wire.starts_with("px13-"))
            return {wire==profileConflict ? GpuState::conflict : GpuState::ready,wire};
        const auto sep=wire.find('\n');
        constexpr std::string_view prefix="px13-v1 ";
        if (wire.starts_with(prefix) && sep!=wire.npos && sep+1<wire.size()) {
            const auto code=std::string_view(wire).substr(prefix.size(),sep-prefix.size());
            for (auto [key,name]:codes) if (code==name) return {key,wire.substr(sep+1)};
        }
        return {GpuState::stopped,"Неизвестный формат состояния GPU. Проверьте версию службы."};
    }
};
}
