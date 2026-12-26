#include "profiles.h"
#include "shortcut.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

Profile Profile::from(const Settings &s) {
    Profile p{{s.clockwise,s.counter,s.tap,s.longTap},s.shortcuts,s.menu};
    for (int i=0;i<4;i++) if (p.actions[i]!=Action::Shortcut) p.shortcuts[i]=0;
    return p;
}
void Profile::apply(Settings &s) const {
    s.clockwise=actions[0]; s.counter=actions[1]; s.tap=actions[2]; s.longTap=actions[3];
    s.shortcuts=shortcuts;
    s.menu=menu;
}
bool Profile::valid() const {
    for (int i=0;i<4;i++) {
        if (actions[i]<Action::None || actions[i]>=Action::Count) return false;
        if (actions[i]==Action::Shortcut && !Shortcut::parse(shortcuts[i]).size) return false;
    }
    return true;
}
Settings Settings::forApp(const QString &id) const {
    Settings result=*this;
    result.apps.clear();
    auto it=apps.constFind(id);
    if (it!=apps.cend()) it->apply(result);
    return result;
}
uint Settings::requiredDevices() const {
    uint mask=inputDevices();
    for (auto i=apps.cbegin();i!=apps.cend();++i) mask|=forApp(i.key()).inputDevices();
    return mask;
}
bool Settings::requiresDesktop() const {
    if (switches()) return true;
    for (auto i=apps.cbegin();i!=apps.cend();++i) if (forApp(i.key()).switches()) return true;
    return false;
}
namespace Profiles {
QString normalize(QString id) {
    id=id.trimmed().toLower();
    if (id.endsWith(".desktop")) id.chop(8);
    return id;
}
bool validId(const QString &id) {
    static const QRegularExpression allowed(R"(\A[a-z0-9_][a-z0-9_.-]{0,127}\z)");
    return allowed.match(id).hasMatch() && normalize(id)==id && id!="px13-dial-menu";
}
bool valid(const Settings &s) {
    if (s.apps.size()>limit) return false;
    for (auto i=s.apps.cbegin();i!=s.apps.cend();++i)
        if (!validId(i.key()) || !i->valid() || !s.forApp(i.key()).valid()) return false;
    return true;
}
static QJsonObject encode(const Profile &p) {
    QJsonArray actions,keys;
    for (int i=0;i<4;i++) {
        actions.append(int(p.actions[i]));
        keys.append(p.actions[i]==Action::Shortcut ? p.shortcuts[i] : 0);
    }
    return {{"actions",actions},{"keys",keys},{"menu",p.menu}};
}
static bool decode(const QJsonObject &obj,Profile &p) {
    auto actions=obj["actions"].toArray(),keys=obj["keys"].toArray();
    if (obj.size()!=3 || !obj["menu"].isBool() || actions.size()!=4 || keys.size()!=4) return false;
    p.menu=obj["menu"].toBool();
    for (int i=0;i<4;i++) {
        p.actions[i]=Action(actions.at(i).toInt(-1));
        p.shortcuts[i]=keys.at(i).toInt(-1);
        if (p.shortcuts[i]<0) return false;
        if (p.actions[i]!=Action::Shortcut) p.shortcuts[i]=0;
    }
    return p.valid();
}
static QJsonObject applications(const Settings &s) {
    QJsonObject obj;
    for (auto i=s.apps.cbegin();i!=s.apps.cend();++i) obj.insert(i.key(),encode(*i));
    return obj;
}
static bool readApps(Settings &s,const QJsonObject &obj) {
    if (obj.size()>limit) return false;
    Settings next=s;
    next.apps.clear();
    for (auto i=obj.begin();i!=obj.end();++i)
        if (!validId(i.key()) || !decode(i.value().toObject(),next.apps[i.key()])) return false;
    if (!next.valid()) return false;
    s=next;
    return true;
}
QByteArray saveApps(const Settings &s) {
    return QJsonDocument(applications(s)).toJson(QJsonDocument::Compact);
}
bool loadApps(Settings &s,const QByteArray &data) {
    if (data.isEmpty() || data.size()>maxBytes) return false;
    auto doc=QJsonDocument::fromJson(data);
    if (!doc.isObject()) return false;
    const auto obj=doc.object();
    if (readApps(s,obj)) return true;
    // Salvage intact entries for the editor only. Import remains all-or-nothing.
    s.apps.clear();
    for (auto i=obj.begin();i!=obj.end() && s.apps.size()<limit;++i) {
        Profile p;
        if (!validId(i.key()) || !decode(i.value().toObject(),p)) continue;
        auto effective=s;
        effective.apps.clear();
        p.apply(effective);
        if (effective.valid()) s.apps.insert(i.key(),p);
    }
    return false;
}
QByteArray serialize(const Settings &s) {
    if (!s.valid() || !Profile::from(s).valid()) return {};
    return QJsonDocument(QJsonObject{{"version",1},{"default",encode(Profile::from(s))},
                                    {"applications",applications(s)}}).toJson();
}
bool parse(Settings &s,const QByteArray &data) {
    if (data.size()>maxBytes) return false;
    const auto obj=QJsonDocument::fromJson(data).object();
    Profile common{};
    if (obj.size()!=3 || obj["version"].toInt()!=1 || !obj["applications"].isObject() ||
        !decode(obj["default"].toObject(),common)) return false;
    Settings next=s;
    common.apply(next);
    if (!readApps(next,obj["applications"].toObject())) return false;
    s=next;
    return true;
}
}
