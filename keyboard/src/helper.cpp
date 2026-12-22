// One privileged action. No input paths, shell commands or arbitrary EC values.
#include "trial.h"
#include <QCryptographicHash>
#include <QFile>
#include <QRegularExpression>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace {
using namespace keyboard;
[[noreturn]] void fail() { throw std::runtime_error("ACPI"); }

QByteArray bytes(const char *path) {
    QFile f(QString::fromLatin1(path));
    if (!f.open(QIODevice::ReadOnly)) fail();
    return f.readAll();
}

bool supported() {
    return bytes("/sys/class/dmi/id/product_name").trimmed()=="ProArt PX13 HN7306EA"
        && bytes("/sys/class/dmi/id/bios_version").trimmed()=="HN7306EA.310"
        && bytes("/sys/class/leds/asus::kbd_backlight/max_brightness").trimmed()=="3"
        && QCryptographicHash::hash(bytes("/sys/firmware/acpi/tables/DSDT"),
                                    QCryptographicHash::Sha256).toHex()
            == "5db5f363a778f62f3aaa9825c13f28f08f3157a71aab04b21dbbe4bf28e4afb8";
}

qint64 nowMs() {
    timespec ts{};
    if (clock_gettime(CLOCK_BOOTTIME, &ts)) fail();
    return ts.tv_sec * 1000LL + ts.tv_nsec/1000000;
}

class Device {
    int fd = -1;
    QByteArray response() {
        QByteArray data;
        auto deadline=nowMs()+1000;
        while (data.size()<16384) {
            pollfd p{fd,POLLIN,0};
            auto remaining=deadline-nowMs();
            if (remaining<=0 || poll(&p,1,int(remaining))<=0) fail();
            char buf[4096];
            ssize_t n=::read(fd,buf,sizeof buf);
            if (n<0 && errno==EAGAIN) continue;
            if (n<=0) fail();
            data.append(buf,n);
            if (data.endsWith("\n- ")) return data;
        }
        fail();
    }
    int request(const QByteArray &method) {
        const auto cmd="execute \\_SB.PCI0.SBRG.EC0."+method+"\n";
        if (::write(fd,cmd.constData(),cmd.size())!=cmd.size()) fail();
        auto reply=response();
        if (!reply.contains(method.left(4)) || reply.toLower().contains("failed") ||
            reply.count("[Integer]")!=1) fail();
        auto match=QRegularExpression(R"(\[Integer\]\s*=\s*([0-9A-Fa-f]+))").match(QString::fromLatin1(reply));
        bool ok=false;
        auto v=match.captured(1).toUInt(&ok,16);
        if (!ok || v>255) fail();
        return int(v);
    }
public:
    Device() {
        fd=open("/sys/kernel/debug/acpi/acpidbg",O_RDWR|O_NONBLOCK|O_CLOEXEC);
        if (fd<0) fail();
        try { response(); } catch (...) { close(fd); throw; }
    }
    Device(const Device&)=delete;
    ~Device() { close(fd); }
    int level() {
        bool ok=false;
        int n=bytes("/sys/class/leds/asus::kbd_backlight/brightness").trimmed().toInt(&ok);
        if (!ok || n<0 || n>3) fail();
        return n;
    }
    int read() { return request("ST8E 0x1F 0x00"); }
    void write(int code) {
        bool allowed=code==0 || code==85 || code==170 || code==255;
        for (int n=1;n<=100;++n) allowed |= code==codeFor(n);
        if (!allowed || request("ST9E 0x1F 0xFF 0x"+QByteArray::number(code,16).rightJustified(2,'0'))!=0)
            fail();
    }
};

int guarded(int percent) {
    int original;
    int status=0;
    {
        Device device;
        original=device.read();
        if (!matches(device,original)) return Refused;
        const auto start=nowMs();
        const auto child=fork();
        if (child<0) return Refused;
        if (!child) {
            try {
                auto waitUntil=[start](int ms) {
                    const auto remaining=start+ms-nowMs();
                    if (remaining>0) usleep(remaining*1000);
                    if (nowMs()>start+ms+500) fail();
                };
                _exit(trial(device,original,percent,waitUntil,[]{
                    const char msg[]="ACTIVE\n";
                    (void)!::write(STDOUT_FILENO,msg,sizeof(msg)-1);
                }));
            } catch (...) { _exit(Unverified); }
        }
        // Keep a second process available if the worker dies or times out.
        for (;;) {
            auto done=waitpid(child,&status,WNOHANG);
            if (done==child) break;
            if (done<0 && errno!=EINTR) return Unverified;
            if (nowMs()-start>11500) {
                kill(child,SIGKILL);
                while (waitpid(child,&status,0)<0 && errno==EINTR) {}
                status=-1;
                break;
            }
            usleep(50000);
        }
        if (status!=-1 && WIFEXITED(status) && WEXITSTATUS(status)<=Interrupted)
            return WEXITSTATUS(status);
    }
    // A failed exchange can leave an unread response. Open a fresh session.
    for (int i=0;i<2;++i) {
        usleep(250000);
        try {
            Device backup;
            if (recover(backup,original)) return Interrupted;
        } catch (...) {}
    }
    return Unverified;
}
}

int main(int argc,char **argv) {
    if (argc!=2 || geteuid()!=0) return keyboard::Refused;
    int percent=QByteArray(argv[1]).toInt();
    if (keyboard::codeFor(percent)<0) return keyboard::Refused;
    for (int sig : {SIGINT,SIGTERM,SIGHUP,SIGPIPE}) signal(sig,SIG_IGN);
    try {
        if (!supported()) return keyboard::Refused;
        return guarded(percent);
    } catch (...) { return keyboard::Unverified; }
}
