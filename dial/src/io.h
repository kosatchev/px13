#pragma once
#include "dial.h"
#include "output.h"
#include <QDir>
#include <libevdev/libevdev.h>
#include <libevdev/libevdev-uinput.h>
#include <linux/hidraw.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <memory>
using Evdev=std::unique_ptr<libevdev,decltype(&libevdev_free)>;

struct Sink {
    int hid=-1;
    int input=-1;
    bool openingLight=false, lightFailed=false;
    bool grab(bool on) {return ioctl(input, EVIOCGRAB, int(on))==0;}
    libevdev_uinput *keys=nullptr;
    ~Sink() {
        if (keys) libevdev_uinput_destroy(keys);
        if (hid>=0) close(hid);
    }
    bool init(const QString &path,const Settings &s) {
        if (s.light) {
            openingLight=true;
            const QString parent=QDir("/sys/class/input/"+QFileInfo(path).fileName()+"/device/device").canonicalPath();
            if (!QFileInfo(parent).fileName().startsWith("0018:093A:3034.")) return false;
            auto list=QDir(parent+"/hidraw").entryList({"hidraw*"},QDir::Dirs);
            if (list.size()!=1) return false;
            hid=open(qPrintable("/dev/"+list.first()),O_RDWR|O_CLOEXEC|O_NOFOLLOW);
            hidraw_devinfo info{};
            if (hid<0 || ioctl(hid,HIDIOCGRAWINFO,&info)<0 || info.bustype!=BUS_I2C ||
                info.vendor!=0x093a || info.product!=0x3034) return false;
        }
        openingLight=false;
        Evdev media(libevdev_new(),libevdev_free);
        if (!media) return false;
        libevdev_set_name(media.get(),"PX13 DialPad Media");
        bool needed=false;
        for (int i=1;i<int(Action::Count);++i) {
            auto a=Action(i);
            if (!s.perApp && !s.menu && a!=s.clockwise && a!=s.counter && a!=s.tap && a!=s.longTap) continue;
            if (!mediaKey(a)) continue;
            needed=true;
            if (libevdev_enable_event_code(media.get(),EV_KEY,mediaKey(a),nullptr)<0) return false;
        }
        return !needed || libevdev_uinput_create_from_device(media.get(),LIBEVDEV_UINPUT_OPEN_MANAGED,&keys)==0;
    }
    bool report(Report data) {
        const bool ok=hid>=0 && ioctl(hid,HIDIOCSFEATURE(data.size()),data.data())==int(data.size());
        if (!ok) lightFailed=true;
        return ok;
    }
    bool press(int key) {
        if (!keys) return false;
        auto event=[&](int type,int code,int v) {return libevdev_uinput_write_event(keys,type,code,v)==0;};
        bool down=event(EV_KEY,key,1) && event(EV_SYN,SYN_REPORT,0);
        bool up=event(EV_KEY,key,0) && event(EV_SYN,SYN_REPORT,0);
        return down && up;
    }
};

inline bool matchesPad(libevdev *dev) {
    return libevdev_get_id_vendor(dev)==0x093a && libevdev_get_id_product(dev)==0x3034 &&
           libevdev_get_id_bustype(dev)==BUS_I2C && QString::fromUtf8(libevdev_get_name(dev))==deviceName() &&
           libevdev_get_abs_maximum(dev,ABS_X)==3911 && libevdev_get_abs_maximum(dev,ABS_Y)==2382 &&
           libevdev_has_event_code(dev,EV_KEY,BTN_TOUCH);
}
