// SPDX-License-Identifier: GPL-2.0-or-later
// Standalone diagnostic. No raw EC writes and no user-supplied method or path.
#include "../src/device.h"
#include <array>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <regex>
#include <sstream>
#include <sys/file.h>
#include <sys/wait.h>
#include <time.h>

extern "C" unsigned char *SHA256(const unsigned char *,size_t,unsigned char *);
namespace {
using namespace battery;
constexpr char method[]="execute \\_SB.PCI0.SBRG.EC0.REBC 0x05 0x02\n";
struct Reply {int code,flags;};

Reply parse(const std::string &text) {
    require(text.find("REBC")!=std::string::npos && text.find("failed")==std::string::npos &&
        text.find("Exception")==std::string::npos && text.find("ACPI Error")==std::string::npos,
        "ACPI method failed");
    static const std::regex bytes(R"(\[Buffer\]\s+Length\s+02\s*=\s*(?:0000:\s*)?([0-9a-fA-F]{2})\s+([0-9a-fA-F]{2})\s*(?://[^\n]*)?\n\s*- $)");
    std::smatch m;
    require(std::regex_search(text,m,bytes),"REBC: no readable 2-byte buffer");
    Reply r{std::stoi(m[1],nullptr,16),std::stoi(m[2],nullptr,16)};
    require(r.code || r.flags,"All-zero response (possible EC timeout)");
    return r;
}

void firmware() {
    Device{}.identify();
    require(readLine(dmi/"bios_version")=="HN7306EA.310","Wrong BIOS");
    std::ifstream input("/sys/firmware/acpi/tables/DSDT",std::ios::binary);
    std::array<unsigned char,78392> data;
    input.read(reinterpret_cast<char*>(data.data()),data.size());
    require(input.eof() && !input.bad() && input.gcount()==78391,"DSDT length/read error");
    unsigned char hash[32];
    require(SHA256(data.data(),78391,hash)!=nullptr,"SHA256 error");
    char hex[65];
    for (int i=0;i<32;++i) std::snprintf(hex+i*2,3,"%02x",hash[i]);
    require(!std::strcmp(hex,"5db5f363a778f62f3aaa9825c13f28f08f3157a71aab04b21dbbe4bf28e4afb8"),
            "DSDT mismatch");
    std::puts("HN7306EA.310 DSDT SHA256 verified");
}

long long now() {
    timespec ts{};
    require(!clock_gettime(CLOCK_BOOTTIME,&ts),"clock");
    return ts.tv_sec*1000LL+ts.tv_nsec/1000000;
}
struct Debug {
    int fd=-1;
    std::string response() const {
        std::string text;
        const auto until=now()+1800;
        while (text.size()<16384) {
            pollfd f{fd,POLLIN,0};
            int left=int(until-now());
            require(left>0 && poll(&f,1,left)>0,"acpidbg timeout");
            char buf[4096];
            ssize_t n=read(fd,buf,sizeof(buf));
            if (n<0 && errno==EAGAIN) continue;
            require(n>0,"acpidbg read error");
            text.append(buf,n);
            if (text.ends_with("\n- ")) return text;
        }
        throw std::runtime_error("acpidbg response too long");
    }
    Debug() {
        fd=open("/sys/kernel/debug/acpi/acpidbg",O_RDWR|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
        if (fd<0) throw std::runtime_error(std::string("acpidbg: ")+strerror(errno));
        try {response();}
        catch (...) {close(fd); throw;}
    }
    ~Debug(){close(fd);}
    Reply readEC() const {
        require(write(fd,method,sizeof(method)-1)==ssize_t(sizeof(method)-1),"acpidbg write error");
        auto text=response();
        try {return parse(text);}
        catch (...) {
            auto pos=text.find("[Buffer]");
            if (pos!=std::string::npos) std::fprintf(stderr,"Buffer output: %.150s\n",text.c_str()+pos);
            throw;
        }
    }
};

template<class Bat,class Reader> int sample(Bat &bat,Reader &dbg,int expected) {
    require(bat.threshold()==expected,"External threshold change before sample");
    auto r=dbg.readEC();
    require(bat.threshold()==expected,"External threshold change during sample");
    std::printf("BAT0=%d REBC=%02X %02X byte0=%d\n",expected,r.code,r.flags,r.code);
    return r.code;
}
template<class Bat,class Reader> void series(Bat &bat,Reader &dbg) {
    for (int v:{80,85}) {
        require(bat.threshold()==(v==80?100:80),"Unexpected BAT0 before change");
        bat.writeThreshold(v);
        bat.settle();
        int a=sample(bat,dbg,v);
        bat.settle();
        int b=sample(bat,dbg,v);
        require(a==b,"Unstable EC value");
        if (v==80) require(a==80,"Unexpected EC response at 80%");
    }
}
enum class Mode { Series, Prepare85, Prepare80, Before, After };

constexpr int target(Mode mode) {
    return mode==Mode::Prepare80 ? 80 : 85;
}

template<class Bat> void recover(Bat &bat,Mode mode) {
    auto v=bat.threshold();
    if (v==100) return;
    require(mode==Mode::Series ? (v==80 || v==85) :
            ((mode==Mode::Prepare80 || mode==Mode::Prepare85) && v==target(mode)),
            "External threshold change, refusing overwrite");
    bat.writeThreshold(100);
    bat.settle();
    require(bat.threshold()==100,"BAT0 restoration not confirmed");
}

constexpr char layerPath[]="/sys/module/acpi/parameters/debug_layer";
int layer() {
    std::ifstream file(layerPath);
    std::string line;
    while (std::getline(file,line)) {
        if (line.starts_with("debug_layer = 0x00000000 ")) return 0;
        if (line.starts_with("debug_layer = 0x00000200 ")) return 512;
    }
    throw std::runtime_error("Unknown or externally changed debug_layer");
}
void setLayer(bool diagnostic) {
    const char *text=diagnostic ? "0x200\n" : "0\n";
    int fd=open(layerPath,O_WRONLY|O_NOFOLLOW|O_CLOEXEC);
    require(fd>=0,"No access to debug_layer");
    ssize_t n=write(fd,text,strlen(text));
    require(close(fd)==0 && n==ssize_t(strlen(text)) && layer()==(diagnostic?512:0),
            "debug_layer change not confirmed");
    std::printf("debug_layer=%#x verified\n",layer());
}

constexpr char levelPath[]="/sys/module/acpi/parameters/debug_level";
int level() {
    std::ifstream file(levelPath);
    std::string line;
    while (std::getline(file,line)) {
        if (line.starts_with("debug_level = 0x0000000C ")) return 0x0c;
        if (line.starts_with("debug_level = 0x0000200B ")) return 0x200b;
    }
    throw std::runtime_error("Unknown or externally changed debug_level");
}

bool needsRestore(int before,int after) {
    if (before==after) return false;
    require(before==0x0c && after==0x200b,"Unexpected debug_level transition");
    return true;
}

void restoreLevel(int before) {
    if (needsRestore(before,level())) {
        constexpr char text[]="0x0c\n";
        int fd=open(levelPath,O_WRONLY|O_NOFOLLOW|O_CLOEXEC);
        require(fd>=0,"No access to debug_level");
        ssize_t n=write(fd,text,sizeof(text)-1);
        require(close(fd)==0 && n==ssize_t(sizeof(text)-1),"Cannot restore debug_level");
    }
    require(level()==before,"Check debug_level");
    std::printf("debug_level=%#x verified\n",before);
}

bool blocked(std::istream &cmdline) {
    std::string arg;
    int count=0;
    while (cmdline>>arg) {
        if (arg=="--") break;
        if (arg.starts_with("module_blacklist=")) {
            if (arg!="module_blacklist=asus_wmi") return false;
            ++count;
        }
    }
    return count==1;
}

void checkBoot() {
    std::ifstream cmdline("/proc/cmdline");
    require(blocked(cmdline),"Missing or ambiguous module_blacklist=asus_wmi");
    require(!fs::exists("/sys/module/asus_wmi") && !fs::exists(thresholdPath),
            "asus_wmi or BAT0 threshold present, invalid experiment");
    require(readLine(bat/"type")=="Battery" && readLine(bat/"present")=="1","BAT0 missing");
}

template<class Reader> int readBoot(Reader &dbg) {
    auto a=dbg.readEC();
    usleep(250000);
    auto b=dbg.readEC();
    std::printf("REBC=%02X %02X, %02X %02X\n",a.code,a.flags,b.code,b.flags);
    require(a.code==b.code,"Unstable EC byte");
    require((a.code & 0x7f)>0 && (a.code & 0x7f)<=100,"Unexpected EC encoding");
    return a.code;
}

template<class Bat,class Reader> void confirm(Bat &bat,Reader &dbg,int expected) {
    require(sample(bat,dbg,expected)==expected,"EC value mismatch");
    bat.settle();
    require(sample(bat,dbg,expected)==expected,"Unstable EC value");
}

template<class Bat,class Reader> void prepare(Bat &bat,Reader &dbg,Mode mode) {
    require(mode==Mode::Prepare80 || mode==Mode::Prepare85,"Invalid preparation mode");
    require(bat.threshold()==100,"Unexpected BAT0 before change");
    bat.writeThreshold(target(mode));
    bat.settle();
    confirm(bat,dbg,target(mode));
}

int measure(Mode mode,Device &bat) {
    Debug dbg;
    int armed[2];
    require(pipe2(armed,O_CLOEXEC|O_NONBLOCK)==0,"No recovery pipe");
    pid_t pid=fork();
    require(pid>=0,"No recovery process");
    if (pid==0) {
        close(armed[0]);
        alarm(12);
        try {
            require(layer()==0,"Mask changed externally");
            setLayer(true);
            if (mode==Mode::After) {
                int value=readBoot(dbg);
                checkBoot();
                std::printf("After boot without asus_wmi: raw=0x%02X bit7=%d low7=%d (enforcement unknown)\n",
                            value,value>>7,value&0x7f);
                _exit(0);
            }
            if (mode==Mode::Before) {
                confirm(bat,dbg,85);
                _exit(0);
            }
            confirm(bat,dbg,100);
            require(write(armed[1],"Y",1)==1,"Could not arm recovery");
            if (mode==Mode::Series) series(bat,dbg);
            else prepare(bat,dbg,mode);
            _exit(0);
        } catch (const std::exception &e) {
            std::fprintf(stderr,"%s\n",e.what());
            _exit(2);
        }
    }
    close(armed[1]);
    int status=0;
    pid_t done;
    do {done=waitpid(pid,&status,0);} while(done<0 && errno==EINTR);
    char mark=0;
    bool started=read(armed[0],&mark,1)==1 && mark=='Y';
    close(armed[0]);
    bool success=done==pid && WIFEXITED(status) && WEXITSTATUS(status)==0;
    bool ok=success && (mode==Mode::Before || mode==Mode::After);
    try {
        if (started && (mode==Mode::Prepare80 || mode==Mode::Prepare85) && success) {
            require(bat.threshold()==target(mode),"Threshold changed after preparation");
            std::printf("Before reboot: BAT0 and EC verified, leaving threshold at %d%%\n",target(mode));
            ok=true;
        } else if (started) {
            recover(bat,mode);
            std::puts("Restoration verified via BAT0=100");
            require(success,"Incomplete series");
            require(sample(bat,dbg,100)==100,"Final EC value mismatch");
            ok=true;
        }
    } catch (const std::exception &e) {std::fprintf(stderr,"%s\n",e.what());}
    if (layer()==512) setLayer(false);
    require(layer()==0,"Check debug_layer");
    return ok ? 0 : 1;
}

int live(Mode mode) {
    require(geteuid()==0,"Administrator authorization required");
    firmware();
    Device bat;
    // Serialize with the optional PX13 watcher without creating any lock file.
    int lock=open(lockPath,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
    if (lock>=0) require(!flock(lock,LOCK_EX|LOCK_NB),"PX13 busy");
    else require(errno==ENOENT,"Cannot check PX13 lock");
    require(layer()==0,"Test requires debug_layer=0");
    if (mode==Mode::After) checkBoot();
    else require(bat.threshold()==(mode==Mode::Before ? 85 : 100),"Unexpected initial threshold");
    for (int sig:{SIGINT,SIGTERM,SIGHUP,SIGPIPE}) signal(sig,SIG_IGN);
    const int initial=level();
    int result=1;
    try {result=measure(mode,bat);}
    catch (const std::exception &e) {std::fprintf(stderr,"%s\n",e.what());}
    // Opening acpidbg can select the debugger console level. Restore after close.
    restoreLevel(initial);
    require(layer()==0,"Check debug_layer");
    return result;
}
struct Fake {
    int value=100,reads=0,fail=0;
    int threshold() {return value;}
    void writeThreshold(int v){value=v;}
    Reply readEC(){
        require(++reads!=fail,"Simulated failure");
        return {value,0};
    }
    void settle(){}
};
void test() {
    require(needsRestore(0x0c,0x200b) && !needsRestore(0x0c,0x0c) &&
            !needsRestore(0x200b,0x200b),"Unexpected debug level recovery");
    bool rejectedLevel=false;
    try {needsRestore(0x200b,0x0c);} catch (...) {rejectedLevel=true;}
    require(rejectedLevel,"External debug level change ignored");
    require(parse("REBC\n [Buffer] Length 02 =     0000: 64 18      // d.\n\n- ").code==100,"parser");
    for (auto s:{"REBC [Buffer] Length 02 = \n- ","REBC [Buffer] Length 02 = 00 00\n- ",
                 "REBC [Buffer] Length 03 = 50 10 01\n- "}) {
        bool rejected=false;
        try {parse(s);} catch (...) {rejected=true;}
        require(rejected,"Bad sample accepted");
    }
    for (int i=0;i<=4;++i) {
        Fake f;
        f.fail=i;
        bool failed=false;
        try {series(f,f);} catch (...) {failed=true;}
        recover(f,Mode::Series);
        require(f.value==100 && failed==(i!=0),"Recovery failure");
    }
    std::istringstream good("quiet module_blacklist=asus_wmi splash");
    require(blocked(good),"Valid boot parameters rejected");
    for (auto s:{"quiet","module_bkacklist=asus_wmi","module_blacklist=asus-wmi","-- module_blacklist=asus_wmi",
                 "module_blacklist=asus_wmi module_blacklist=other","foo=module_blacklist=asus_wmi"}) {
        std::istringstream bad(s);
        require(!blocked(bad),"Invalid boot parameters accepted");
    }
    for (auto mode:{Mode::Prepare80,Mode::Prepare85}) {
        int expected=mode==Mode::Prepare80 ? 80 : 85;
        for (int i=0;i<=2;++i) {
            Fake f;
            f.fail=i;
            bool failed=false;
            try {prepare(f,f,mode);} catch (...) {failed=true;recover(f,mode);}
            require(failed==(i!=0) && f.value==(i?100:expected),"Reboot preparation failure");
        }
        Fake external{expected==80 ? 85 : 80};
        bool rejected=false;
        try {recover(external,mode);} catch (...) {rejected=true;}
        require(rejected && external.value!=100,"External threshold overwritten");
    }
    struct Pair {
        int first,second,reads=0;
        Reply readEC(){return {reads++ ? second : first,8+reads};}
    };
    for (auto pair:{Pair{80,80},Pair{85,85},Pair{100,100},Pair{0xd0,0xd0},Pair{0xd5,0xd5},
                   Pair{85,100},Pair{0,0},Pair{101,101},Pair{0x80,0x80},Pair{0xd0,80},Pair{255,255}}) {
        int v=-1;
        try {v=readBoot(pair);} catch (...) {}
        require(v==((pair.first==pair.second && (pair.first==80 || pair.first==85 ||
                     pair.first==100 || pair.first==0xd0 || pair.first==0xd5)) ?
                     pair.first : -1),"Unexpected boot result");
    }
    std::puts("PASS parser, recovery, reboot preparation, blacklist, EC samples");
}
}
int main(int argc,char **argv) {
    setbuf(stdout,nullptr);
    try {
        if (argc==2 && !strcmp(argv[1],"--test")) {test();return 0;}
        if (argc==2 && !strcmp(argv[1],"--measure")) return live(Mode::Series);
        if (argc==2 && !strcmp(argv[1],"--prepare-reboot")) return live(Mode::Prepare85);
        if (argc==2 && !strcmp(argv[1],"--prepare-reboot-80")) return live(Mode::Prepare80);
        if (argc==2 && !strcmp(argv[1],"--before-reboot")) return live(Mode::Before);
        if (argc==2 && !strcmp(argv[1],"--after-reboot")) return live(Mode::After);
        return 2;
    } catch (const std::exception &e) {
        std::fprintf(stderr,"%s\n",e.what());
        return 1;
    }
}
