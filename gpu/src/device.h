// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "control.h"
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
#else
inline const fs::path configFile="/etc/px13/gpu.conf";
#endif
inline const fs::path journal="/run/px13-gpu/transaction";
inline std::string readText(const fs::path &path) {
    std::ifstream f(path);
    require(f.good(),"Нет доступа к параметру устройства или файлу");
    std::string data{std::istreambuf_iterator<char>(f),{}};
    while (!data.empty() && std::isspace(static_cast<unsigned char>(data.back()))) data.pop_back();
    return data;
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
    std::istringstream input(text);
    std::string extra;
    require((input>>c.enabled>>c.caps[0]>>c.caps[1]>>c.caps[2]>>c.manual) && !(input>>extra),
            "Неверный формат gpu.conf");
    c.validate();
    return c;
}
inline std::string encode(const Config &c) {
    c.validate();
    std::ostringstream s;
    s<<c.enabled;
    for (auto v:c.caps) s<<' '<<v;
    s<<' '<<c.manual<<'\n';
    return s.str();
}
inline Config config() {
    return fs::exists(configFile) ? decode(readText(configFile)) : Config{};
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
struct Device {
    fs::path path;
    fs::path gpu() {
        if (path.empty()) path=findGpu();
        require(matches(path),"GPU недоступен");
        return path;
    }
    std::string id() {return gpu().filename();}
    bool online() const { return readText("/sys/class/power_supply/AC0/online")=="1"; }
    State state() {
        auto p=gpu();
        return parseState(readText(p/"power_dpm_force_performance_level"),readText(p/"pp_od_clk_voltage"));
    }
    void put(const char *file,std::string text) {
        text+='\n';
        int fd=open((gpu()/file).c_str(),O_WRONLY|O_CLOEXEC|O_NOFOLLOW);
        require(fd>=0,"Драйвер не разрешил изменение параметра");
        ssize_t n=write(fd,text.data(),text.size());
        require(close(fd)==0 && n==ssize_t(text.size()),"Ошибка записи AMDGPU");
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
