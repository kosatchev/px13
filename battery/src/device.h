// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "control.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace battery {
namespace fs=std::filesystem;
#ifdef PX13_FIXTURE
inline const fs::path configPath="config/battery.conf";
inline const fs::path bat="BAT0";
inline const fs::path dmi="dmi";
inline constexpr char lockPath[]="test.lock";
inline const fs::path fullPath="temporary-full";
#else
inline const fs::path configPath="/etc/px13/battery.conf";
inline const fs::path bat="/sys/class/power_supply/BAT0";
inline const fs::path dmi="/sys/class/dmi/id";
inline constexpr char lockPath[]="/run/px13-battery.lock";
inline const fs::path fullPath="/run/px13-battery.full";
#endif
inline const fs::path pendingPath=fullPath.string()+".pending";
inline const fs::path savePath=fullPath.string()+".save";
inline const std::string syncPath=std::string(lockPath)+".sync";
inline const fs::path thresholdPath=bat/"charge_control_end_threshold";

struct Lock {
    int fd;
    explicit Lock(const char *path=lockPath) : fd(open(path,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600)) {
        require(fd>=0,"Не удалось открыть блокировку BAT0");
        if (flock(fd,LOCK_EX)<0) {
            close(fd);
            throw std::runtime_error("Не удалось получить блокировку BAT0");
        }
    }
    ~Lock() {close(fd);}
    Lock(const Lock &)=delete;
    Lock &operator=(const Lock &)=delete;
};

// Keep a sequence number in the private sync file across acknowledgements.
// The helper polls its length so that it never emits a read-only CLOSE
// (reserved for write completion). The controller lock serializes issuing
// a ticket, taking the inotify snapshot and acknowledging that same ticket.
struct SyncTicket {
    using Id=std::uint64_t;
    static constexpr off_t pending=sizeof(Id), confirmed=pending+1, gap=pending+2;
    static Id read(int fd) {
        Id id=0;
        const auto n=pread(fd,&id,sizeof(id),0);
        require(n>=0,"Ошибка чтения номера запроса BAT0");
        return n==sizeof(id) ? id : 0;
    }
    static bool issue(int fd) {
        const Id id=read(fd)+1;
        return id && ftruncate(fd,pending)==0 && pwrite(fd,&id,sizeof(id),0)==sizeof(id);
    }
    static void acknowledge(int fd,Id id,bool continuous) {
        if (id && read(fd)==id)
            require(ftruncate(fd,continuous ? confirmed : gap)==0,"Ошибка подтверждения синхронизации BAT0");
    }
};

inline std::string readLine(const fs::path &path) {
    std::ifstream f(path);
    require(f.good(),"Не удалось прочитать параметр BAT0 или файл конфигурации");
    char buf[128];
    f.read(buf,sizeof buf);
    require(f.eof() && f.gcount()>0 && !f.bad(),"Пустой или слишком длинный параметр");
    std::string s(buf,f.gcount());
    if (s.back()=='\n') s.pop_back();
    return s;
}
inline Config readConfig(const fs::path &path) {
    return fs::exists(path) ? Config::parse(readLine(path)) : Config{};
}
inline void saveConfig(const fs::path &path,Config config) {
    auto line=config.encode()+"\n";
    auto tmp=path.string()+".XXXXXX";
    int fd=mkstemp(tmp.data());
    require(fd>=0,"Не удалось создать файл настройки");
    bool ok=fchmod(fd,0644)==0 && write(fd,line.data(),line.size())==ssize_t(line.size()) && fsync(fd)==0;
    if (close(fd)!=0 || !ok || rename(tmp.c_str(),path.c_str())!=0) {
        unlink(tmp.c_str());
        throw std::runtime_error("Не удалось сохранить порог");
    }
}

struct Device {
    int pendingSave() const { return fs::exists(savePath) ? readConfig(savePath).limit : 0; }
    void stageSave(int goal) {
        if (goal) saveConfig(savePath,{true,goal});
        else fs::remove(savePath);
    }
    bool isFull() const { return fs::exists(fullPath); }
    bool pending() const { return fs::exists(pendingPath); }
    void clearPendingFull() { fs::remove(pendingPath); }
    void prepareFull() {
        int fd=open(pendingPath.c_str(),O_CREAT|O_WRONLY|O_NOFOLLOW|O_CLOEXEC,0644);
        require(fd>=0 && close(fd)==0,"Не удалось подготовить временную зарядку");
    }
    void markFull(bool full) {
        if (full) {
            if (!pending()) prepareFull();
            fs::rename(pendingPath,fullPath);
        } else {
            fs::remove(fullPath);
            clearPendingFull();
        }
    }
    Config load() const { return readConfig(configPath); }
    void store(Config c) { saveConfig(configPath,c); }
    void identify() const {
        require(readLine(dmi/"sys_vendor")=="ASUS" &&
                readLine(dmi/"product_name")=="ProArt PX13 HN7306EA" &&
                readLine(dmi/"board_name")=="HN7306EA","Неизвестная модель ноутбука");
    }
    int threshold() const {
        require(fs::exists(thresholdPath),"BAT0 не предоставляет порог зарядки");
        require(readLine(bat/"type")=="Battery" && readLine(bat/"present")=="1",
                "Не удалось подтвердить наличие BAT0");
        try { return percent(readLine(thresholdPath)); }
        catch (const std::runtime_error &) {
            throw std::runtime_error("BAT0 доступна, но порог не подтверждён. Проверьте журнал драйвера PX13 и повторите чтение");
        }
    }
    void settle() const { usleep(250000); }
    void writeThreshold(int value) {
        require(value>=0 && value<=100,"Порог вне допустимых границ");
        const auto text=std::to_string(value)+"\n";
        int fd=open(thresholdPath.c_str(),O_WRONLY|O_TRUNC|O_NOFOLLOW|O_CLOEXEC);
        require(fd>=0,"Нет доступа к порогу BAT0");
        ssize_t count=write(fd,text.data(),text.size());
        const bool ok=close(fd)==0 && count==ssize_t(text.size());
        // Mark the end of our write in the observer's own inotify queue.
        // A read-only close on the private sync file is distinct from a
        // flush request (writable close) and never changes its contents.
        const int boundary=open(syncPath.c_str(),O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
        if (boundary>=0) close(boundary);
        require(ok,"Драйвер отклонил порог зарядки");
    }
};
}
