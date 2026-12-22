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
    CHECK(Settings::load() == s);
    s.step = 30;
    CHECK(s.save() && Settings::load() == s);
    auto bad = s;
    bad.center = 950;
    CHECK(!bad.save() && Settings::load() == s);
    Dial d(s);
    d.sample(3800,100,true,0);
    CHECK(d.sample(3800,100,false,999).isEmpty());
    d.sample(3800,100,true,1000);
    CHECK(!d.sample(3800,100,false,2000).isEmpty() && d.active());
    d.sample(s.x,s.y,true,2010);
    CHECK(d.sample(s.x,s.y,false,2029).isEmpty());
    d.sample(s.x,s.y,true,2030);
    CHECK(d.sample(s.x,s.y,false,2050) == "Центр");
    d.sample(s.x+300,s.y,true,2060);
    CHECK(d.sample(s.x,s.y+300,true,2070) == "По часовой × 3");
    CHECK(d.sample(s.x+300,s.y,true,2080) == "Против часовой × 3");
    d.sample(s.x,s.y,true,2090);
    CHECK(d.sample(s.x,s.y,false,2200).isEmpty());
    d.sample(0,0,false,32200);
    CHECK(!d.active());
}
