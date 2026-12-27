// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "control.h"
#include "status.h"
#include "../../common/Power.h"
#include <charconv>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <fcntl.h>
#include <unistd.h>

namespace px {
namespace fs=std::filesystem;
#ifdef PX13_TEST
inline const fs::path configFile="test-config";
inline constexpr char statusPath[]="test-status";
#else
inline const fs::path configFile="/etc/px13/gpu.conf";
inline constexpr char statusPath[]="/run/px13-gpu/status";
#endif
inline const fs::path journal="/run/px13-gpu/transaction";
inline std::string trimEnd(std::string data) {
    while (!data.empty() && std::isspace(static_cast<unsigned char>(data.back()))) data.pop_back();
    return data;
}
inline std::string readText(const fs::path &path) {
    std::ifstream f(path);
    require(f.good(),"Нет доступа к параметру устройства или файлу");
    return trimEnd({std::istreambuf_iterator<char>(f),{}});
}
inline void atomicFile(const fs::path &path,const std::string &text) {
    auto tmp=path.string()+".new";
    int fd=open(tmp.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0644);
    require(fd>=0,"Не удалось открыть временный файл");
    bool ok=write(fd,text.data(),text.size())==ssize_t(text.size()) && fsync(fd)==0;
    require(close(fd)==0 && ok && rename(tmp.c_str(),path.c_str())==0,"Ошибка сохранения");
}
inline Config decode(std::string text) {
    Config c;
    // The original five fields apply to AC only. Never infer battery limits.
    bool v2=text.starts_with("v2 ");
    std::istringstream input(v2 ? text.substr(3) : text);
    auto number=[&] {
        std::string token;
        input>>token;
        int n=0;
        auto result=std::from_chars(token.data(),token.data()+token.size(),n);
        require(result.ec==std::errc{} && result.ptr==token.data()+token.size() &&
                token==std::to_string(n),"Неверный формат gpu.conf");
        return n;
    };
    auto readPolicy=[&](Policy &p) {
        int flag=number();
        require(flag==0 || flag==1,"Неверный флаг управления GPU");
        p.enabled=flag;
        for (auto &v:p.caps) v=number();
        p.manual=number();
    };
    readPolicy(c.mains);
    if (v2) readPolicy(c.battery);
    std::string extra;
    require(!(input>>extra),"Неверный формат gpu.conf");
    c.validate();
    return c;
}
inline std::string encode(const Config &c) {
    c.validate();
    std::ostringstream s;
    s<<"v2";
    for (const auto *p:{&c.mains,&c.battery}) {
        s<<' '<<p->enabled;
        for (auto v:p->caps) s<<' '<<v;
        s<<' '<<p->manual;
    }
    s<<'\n';
    return s.str();
}
inline Config config() {
    return fs::exists(configFile) ? decode(readText(configFile)) : Config{};
}
// The root helper forwards this single argument unchanged. Keep both
// columns together and require an explicit baseline even from older clients.
inline std::string saveRequest(const Config &next,const Config &expected) {
    auto before=encode(expected),after=encode(next);
    before.pop_back();
    after.pop_back();
    return before+"|"+after;
}
struct SaveRequest {
    Config expected,next;
    void verify(const Config &stored) const {
        require(stored==expected,"Настройки GPU изменились. Черновик оставлен на странице. «Сбросить» перечитает файл и отменит правки");
    }
};
inline SaveRequest parseSave(const std::string &request) {
    const auto separator=request.find('|');
    require(separator!=std::string::npos,"Закройте и заново откройте параметры GPU после обновления");
    const auto expected=decode(request.substr(0,separator));
    const auto next=decode(request.substr(separator+1));
    require(request==saveRequest(next,expected),"Неверный формат запроса GPU");
    return {expected,next};
}
inline State parseState(const std::string &mode,std::string table) {
    std::erase_if(table,[](unsigned char ch){return std::isspace(ch);});
    static const std::regex format(
        R"(OD_SCLK:0:([0-9]{1,4})Mhz1:([0-9]{1,4})MhzOD_RANGE:SCLK:600Mhz2900Mhz)",
        std::regex::icase);
    std::smatch m;
    require(std::regex_match(table,m,format),"Неизвестный формат или диапазон AMDGPU");
    return {mode,std::stoi(m[1]),std::stoi(m[2])};
}
inline bool matches(const fs::path &p) {
    return readText(p/"vendor")=="0x1002" && readText(p/"device")=="0x1586" &&
        readText(p/"subsystem_vendor")=="0x1043" && readText(p/"subsystem_device")=="0x1714" &&
        fs::exists(p/"driver") && fs::canonical(p/"driver").filename()=="amdgpu";
}
inline fs::path findGpu() {
    require(readText("/sys/class/dmi/id/product_name")=="ProArt PX13 HN7306EA",
            "Неподдерживаемая модель");
    fs::path found;
    for (const auto &entry:fs::directory_iterator("/sys/bus/pci/devices")) {
        if (!matches(entry.path())) continue;
        require(found.empty(),"Найдено несколько GPU с одинаковыми идентификаторами");
        found=entry.path();
    }
    require(!found.empty(),"Не найден AMDGPU этого PX13");
    return found;
}
// A transient check restarts profile selection, never an individual write.
struct TransientCheck : std::runtime_error { using std::runtime_error::runtime_error; };
inline bool transientIo(int error) {
    return error==EINTR || error==EAGAIN || error==EBUSY || error==EIO || error==ETIMEDOUT;
}
struct Device {
    fs::path path;
    fs::path gpu() {
        if (path.empty()) path=findGpu();
        require(matches(path),"GPU недоступен");
        return path;
    }
    std::string id() {return gpu().filename();}
    bool online() const {
        auto value=px13::acOnline();
        if (!value) throw TransientCheck("Неизвестный источник питания AC0");
        return *value;
    }
    // Only the two live AMDGPU controls may briefly disappear or return
    // no data on wake. Keep identity, profile and journal errors separate.
    static std::string readControl(const fs::path &file) {
        char data[4096];
        const int fd=open(file.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
        const auto n=fd<0 ? -1 : read(fd,data,sizeof data);
        const int error=n<0 ? errno : 0;
        if (fd>=0) close(fd);
        constexpr auto unavailable="Параметры AMDGPU временно недоступны";
        if (error==ENOENT || transientIo(error)) throw TransientCheck(unavailable);
        require(n>=0 && n<ssize_t(sizeof data),"Не удалось прочитать параметры AMDGPU");
        auto value=trimEnd(std::string(data,n));
        if (value.empty()) throw TransientCheck(unavailable);
        return value;
    }
    static State stateAt(const fs::path &p) {
        return parseState(readControl(p/"power_dpm_force_performance_level"),readControl(p/"pp_od_clk_voltage"));
    }
    State state() { return stateAt(gpu()); }
    void put(const char *file,std::string text) {
        text+='\n';
        int fd=open((gpu()/file).c_str(),O_WRONLY|O_CLOEXEC|O_NOFOLLOW);
        require(fd>=0,"Драйвер не разрешил изменение параметра");
        ssize_t n=write(fd,text.data(),text.size());
        const int error=n<0 ? errno : 0;
        const bool closed=close(fd)==0;
        if (transientIo(error))
            throw TransientWrite("Временная ошибка записи AMDGPU");
        require(closed && n==ssize_t(text.size()),"Ошибка записи AMDGPU");
    }
    void mode(std::string s) {put("power_dpm_force_performance_level",s);}
    void od(std::string s) {put("pp_od_clk_voltage",s);}
    std::optional<Record> load() const {
        if (!fs::exists(journal)) return {};
        Record r;
        int phase;
        std::string extra;
        std::istringstream f(readText(journal));
        require((f>>r.id>>r.limit>>phase) && !(f>>extra) && phase>=starting && phase<=automatic,
                "Повреждён журнал транзакции");
        r.phase=static_cast<Phase>(phase);
        return r;
    }
    void save(Record r) {
        atomicFile(journal,r.id+" "+std::to_string(r.limit)+" "+std::to_string(r.phase)+"\n");
    }
    void clear() {fs::remove(journal);}
};
}
