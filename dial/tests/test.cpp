#include "output.h"
#include "profiles.h"
#include <QFile>
#include <vector>
#include "dial.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#define CHECK(condition) do { if (!(condition)) qFatal("Failed at line %d: %s", __LINE__, #condition); } while (false)
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    qputenv("PX13_DIAL_CONFIG", tmp.filePath("dialrc").toUtf8());
    Settings s;
    CHECK(Settings::load() == s && s.exitArea==ExitArea::GestureOnly);
    {
        Settings base;
        auto hidden=base;
        hidden.shortcuts[0]=Qt::Key_A;
        CHECK(Profiles::serialize(hidden)==Profiles::serialize(base));
        CHECK(hidden.save() && Settings::load()==base);
        hidden.clockwise=Action::Shortcut;
        CHECK(!hidden.save() && Profiles::serialize(hidden).isEmpty());
        auto browser=Profile::from(base);
        browser.actions[0]=Action::ScrollDown;
        browser.actions[1]=Action::ScrollUp;
        base.apps.insert(Profiles::normalize("Firefox.desktop"),browser);
        auto editor=Profile::from(base);
        editor.actions[0]=editor.actions[1]=Action::Shortcut;
        editor.shortcuts[0]=int(Qt::CTRL)|Qt::Key_Equal;
        editor.shortcuts[1]=int(Qt::CTRL)|Qt::Key_Minus;
        base.apps.insert("org.kde.kate",editor);
        CHECK(base.save() && Settings::load()==base);
        CHECK(base.requiredDevices()==3 && base.forApp("firefox").scrolls());
        CHECK(base.forApp("org.kde.kate").shortcuts==editor.shortcuts);
        CHECK(base.forApp("elsewhere")==Settings{});
        Settings imported;
        imported.step=25;
        imported.enabled=true;
        auto data=Profiles::serialize(base);
        CHECK(Profiles::parse(imported,data) && imported.apps==base.apps && imported.step==25 && imported.enabled);
        auto snapshot=imported;
        for (auto bad:{QByteArray("{"),QByteArray(65537,' '),QByteArray(data).replace("firefox","../bad"),
                       QByteArray(data).replace("firefox","px13-dial-menu"),
                       QByteArray(data).replace("\"version\": 1","\"version\": 2"),
                       QByteArray(data).replace("\"version\": 1","\"enabled\": true, \"version\": 1"),
                       QByteArray(data).replace(QString::number(editor.shortcuts[0]).toLatin1(),"0"),
                       QByteArray(data).replace("17,","999,")})
            CHECK(!Profiles::parse(imported,bad) && imported==snapshot);
        for (int i=0;i<Profiles::limit;i++) base.apps.insert(QString::number(i),browser);
        CHECK(!base.valid() && Profiles::serialize(base).isEmpty());
    }
    s.step = 30;
    CHECK(s.save() && Settings::load() == s);
    auto bad = s;
    bad.center = 950;
    CHECK(!bad.save() && Settings::load() == s);
    s.clockwise=Action::Next;
    s.counter=Action::Previous;
    s.longTap=Action::Play;
    s.light=false;
    CHECK(s.save() && Settings::load()==s);
    bad=s;
    bad.longMs=bad.tapMs;
    CHECK(!bad.valid());
    bad=s;
    bad.clockwise=Action::Count;
    CHECK(!bad.save());
    QFile legacy(tmp.filePath("dialrc"));
    {
        Settings mixed;
        mixed.enabled=true;
        mixed.apps["firefox"]=Profile::from(mixed);
        mixed.apps["org.kde.kate"]=Profile::from(mixed);
        CHECK(mixed.save() && legacy.open(QFile::ReadOnly));
        auto data=legacy.readAll();
        legacy.close();
        CHECK(data.contains("firefox"));
        auto missingKey=data;
        CHECK(missingKey.contains("Clockwise=volume-up"));
        missingKey.replace("Clockwise=volume-up","Clockwise=shortcut");
        CHECK(legacy.open(QFile::WriteOnly|QFile::Truncate) && legacy.write(missingKey)==missingKey.size());
        legacy.close();
        bool broken=false;
        auto recovered=Settings::load(&broken);
        CHECK(broken && !recovered.enabled && recovered.apps==mixed.apps);
        recovered.light=false;
        CHECK(!recovered.save() && recovered.save(true) && Settings::load()==recovered);
        data.replace("firefox","Firefox");
        CHECK(legacy.open(QFile::WriteOnly|QFile::Truncate) && legacy.write(data)==data.size());
        legacy.close();
        bool damaged=false;
        auto loaded=Settings::load(&damaged);
        CHECK(damaged && !loaded.enabled && loaded.apps.size()==1 && loaded.apps.contains("org.kde.kate"));
        loaded.step=30;
        CHECK(!loaded.save() && legacy.open(QFile::ReadOnly) && legacy.readAll()==data);
        legacy.close();
        CHECK(mixed.save(true) && Settings::load(&damaged)==mixed && !damaged);
        CHECK(!loaded.save(true));
    }
    CHECK(legacy.open(QFile::WriteOnly|QFile::Truncate));
    legacy.write("[DialPad]\nStepDegrees=15\nTap=invalid\nActivationMs=650\n");
    legacy.close();
    {
        QByteArray a,b;
        auto first=Settings::load(nullptr,&a), second=Settings::load(nullptr,&b);
        first.apps["gimp"]=Profile::from(first);
        CHECK(first.save(false,&a));
        second.light=false;
        bool conflict=false;
        CHECK(!second.save(false,&b,&conflict) && conflict && Settings::load()==first);
        first.apps.clear();
        CHECK(first.save(false,&a));
    }
    auto old=Settings::load();
    CHECK(old.step==15 && old.light && old.tap==Action::None && old.clockwise==Action::Louder);
    CHECK(old.exitArea==ExitArea::GestureOnly);
    CHECK(!old.swipeToActivate && old.holdMs==650 && old.exitHoldMs==650);
    {
        Settings cfg;
        cfg.swipeToActivate=true;
        cfg.holdMs=300;
        CHECK(cfg.save() && Settings::load()==cfg);
        auto swipe=[cfg](int time,int x,int y) {
            Dial d(cfg);
            d.sample(3800,100,true,0);
            d.sample(x,y,true,time);
            CHECK(!d.active());
            return d.sample(x,y,false,900).gesture;
        };
        CHECK(swipe(299,3500,400)==Gesture::None);
        CHECK(swipe(300,3500,400)==Gesture::Enabled);
        CHECK(swipe(500,3800,100)==Gesture::None);
        CHECK(swipe(500,3700,200)==Gesture::None);
        CHECK(swipe(500,3800,500)==Gesture::None);
        CHECK(swipe(500,3300,100)==Gesture::None);
        CHECK(swipe(500,3900,500)==Gesture::None);
        Dial cancelled(cfg);
        cancelled.sample(3800,100,true,0);
        cancelled.sample(3500,400,true,450);
        CHECK(cancelled.indicator(450));
        cancelled.sample(3800,100,true,650);
        CHECK(!cancelled.indicator(650));
        CHECK(cancelled.sample(3800,100,false,700).gesture==Gesture::None);
        for (int path=0;path<3;++path) {
            Dial d(cfg);
            for (int t:{0,1000}) {
                d.sample(3800,100,true,t);
                if (path==0) d.sample(3730,155,true,t+250); // drift during hold
                if (path==1) d.sample(3590,160,true,t+350); // curved start
                d.sample(3550,350,true,t+400);
                if (path==2) d.sample(3580,280,true,t+450); // finger rolls on lift
                CHECK(d.indicator(t+455)!=d.active());
                CHECK(d.sample(3580,280,false,t+460).gesture==
                      (t==0 ? Gesture::Enabled : Gesture::Disabled));
                CHECK(d.sample(3580,280,false,t+470).gesture==Gesture::None);
            }
        }
    }
    for (auto mode:{ExitArea::GestureOnly,ExitArea::Corner,ExitArea::Anywhere,ExitArea::Outside}) {
        auto profile=s;
        profile.exitArea=mode;
        CHECK(profile.save() && Settings::load()==profile);
    }
    bad=s;
    bad.exitArea=ExitArea::Count;
    CHECK(!bad.save());
    for (auto mode:{ExitArea::Outside,ExitArea::Corner,ExitArea::Anywhere}) {
        auto settings=s;
        settings.exitArea=mode;
        Dial test(settings);
        auto corner=[&](int t,int elapsed){
            test.sample(3800,100,true,t);
            return test.sample(3800,100,false,t+elapsed).gesture;
        };
        CHECK(corner(0,100)==Gesture::None && !test.active());
        CHECK(corner(1000,1000)==Gesture::Enabled);
        CHECK(corner(2100,19)==Gesture::None && test.active());
        CHECK(corner(2200,301)==Gesture::None && test.active());
        CHECK(corner(2600,20)==Gesture::Disabled && !test.active());
        CHECK(corner(3000,1000)==Gesture::Enabled);
        CHECK(corner(4100,300)==Gesture::Disabled && !test.active());
    }
    Dial d(s);
    d.sample(3800,100,true,0);
    CHECK(d.holdProgress(500)==0.5);
    CHECK(d.sample(3800,100,false,999).gesture==Gesture::None);
    d.sample(3800,100,true,1000);
    CHECK(d.sample(3800,100,false,2000).gesture==Gesture::Enabled && d.active() && !d.indicator(2000));
    d.sample(s.x,s.y,true,2010);
    CHECK(d.sample(s.x,s.y,false,2029).gesture==Gesture::None);
    d.sample(s.x,s.y,true,2030);
    CHECK(d.sample(s.x,s.y,false,2050).action==Action::Mute);
    d.sample(s.x+300,s.y,true,2060);
    auto a=d.sample(s.x,s.y+300,true,2070);
    CHECK(a.action==Action::Next && a.count==3);
    auto b=d.sample(s.x+300,s.y,true,2080);
    CHECK(b.action==Action::Previous && b.count==3);
    d.sample(s.x,s.y,true,2090);
    CHECK(d.sample(s.x,s.y,false,2200).gesture==Gesture::None);
    d.sample(s.x,s.y,true,2300);
    CHECK(d.holdProgress(2900)==1);
    CHECK(d.sample(s.x,s.y,false,2900).action==Action::Play);
    CHECK(d.sample(s.x,s.y,false,2910).gesture==Gesture::None);
    d.sample(s.x,s.y,true,3000);
    d.cancelTouch();
    CHECK(d.sample(s.x,s.y,false,3700).gesture==Gesture::None);
    CHECK(d.sample(0,0,false,33700).gesture==Gesture::Timeout && !d.active());
    d.sample(3800,100,true,34000);
    CHECK(d.sample(3800,100,false,35000).gesture==Gesture::Enabled);
    CHECK(d.sample(3800,100,true,65000).gesture==Gesture::Timeout);
    CHECK(!d.indicator(66000) && !d.active());
    CHECK(d.sample(3800,100,false,66000).gesture==Gesture::None && !d.active());
    Settings outside;
    outside.exitArea=ExitArea::Outside;
    Dial lit(outside);
    lit.sample(3800,100,true,0);
    lit.sample(3800,100,false,1000);
    CHECK(lit.indicator(1000));
    lit.sample(0,0,false,31000);
    CHECK(!lit.indicator(31000));
    lit.sample(3800,100,true,32000);
    lit.sample(3800,100,false,33000);
    lit.sample(2200,800,true,34000);
    CHECK(!lit.indicator(34000));
    CHECK(lit.sample(2200,800,false,34100).gesture==Gesture::Disabled && !lit.active());
    struct Fake {
        std::vector<Report> reports;
        std::vector<int> keys;
        int fail=0;
        bool report(Report r) {reports.push_back(r); return int(reports.size())!=fail;}
        bool press(int key) {keys.push_back(key);return true;}
    } sink;
    Output out(sink);
    CHECK(out.send({Gesture::Clockwise,Action::Louder,2},true));
    CHECK(out.send({Gesture::Tap,Action::Mute},true));
    CHECK(out.stop() && out.stop());
    CHECK((sink.keys==std::vector<int>{KEY_VOLUMEUP,KEY_VOLUMEUP,KEY_MUTE}));
    CHECK((sink.reports==std::vector<Report>{{13,20,3,96,173},{13,20,3,1,173},
                                             {13,20,3,97,173},{13,20,3,0,173}}));
    sink.reports.clear();
    sink.fail=2;
    CHECK(!out.send({},true) && out.stop() && sink.reports.size()==4);
    CHECK(out.send({},false) && sink.reports.size()==4);
}
