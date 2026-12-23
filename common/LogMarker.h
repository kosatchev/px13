// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdexcept>
#include <cerrno>
#include <string_view>

namespace px13 {
inline bool enabledAt(const std::filesystem::path &path) {
    struct stat st{};
    return lstat(path.c_str(),&st)==0 && S_ISREG(st.st_mode);
}
inline void diagnosticsAt(const std::filesystem::path &path,bool on) {
    if (on) {
        int fd=open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0644);
        if (fd<0 && errno==EEXIST && enabledAt(path)) return;
        if (fd<0) throw std::runtime_error("Не удалось начать запись в журнал");
        close(fd);
    } else if (unlink(path.c_str())<0 && errno!=ENOENT) {
        throw std::runtime_error("Не удалось остановить запись в журнал");
    }
}
inline bool loggingMode(std::string_view mode) {
    if (mode=="on") return true;
    if (mode=="off") return false;
    throw std::runtime_error("Ожидается on или off");
}

// Invoked with the battery lock held or on the GPU daemon's event loop.
template<class Save>
void saveWithLogging(const std::filesystem::path &path,bool on,Save save) {
    const bool before=enabledAt(path);
    if (before!=on) diagnosticsAt(path,on);
    try { save(); }
    catch (...) {
        if (before!=on) diagnosticsAt(path,before);
        throw;
    }
}
}
