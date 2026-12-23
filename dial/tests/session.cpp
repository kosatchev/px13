#include "protocol.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QProcess>
#include <QThread>
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include <unistd.h>
#include <cstring>
#define CHECK(condition) do { if (!(condition)) qFatal("Failed at line %d: %s", __LINE__, #condition); } while (false)

static bool ready(int fd) {
    pollfd f{fd,POLLIN,0};
    return poll(&f,1,2000)>0;
}
static void expect(int fd,const Settings &s) {
    Wire::Profile packet{};
    CHECK(ready(fd) && recv(fd,packet.data(),sizeof(packet),MSG_TRUNC)==sizeof(packet));
    CHECK(packet==Wire::encode(s));
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    QString exe=QString::fromLocal8Bit(argv[1]);
    int listener=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    std::strcpy(addr.sun_path,"fixture.sock");
    CHECK(!bind(listener,reinterpret_cast<sockaddr *>(&addr),sizeof(addr)));
    CHECK(!listen(listener,1));
    Settings s;
    s.enabled=true;
    CHECK(s.save());
    CHECK(QProcess::execute(exe,{"--login"})==0);
    s.autoStart=true;
    CHECK(s.save());
    QProcess agent;
    agent.setProcessChannelMode(QProcess::ForwardedChannels);
    agent.start(exe,{"--login"});
    CHECK(agent.waitForStarted() && ready(listener));
    int fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
    expect(fd,s);
    auto call=QDBusMessage::createMethodCall(Wire::service,"/DialPad",Wire::service,"Status");
    for (auto state : {Wire::State::LockError,Wire::State::Locked,Wire::State::Waiting,Wire::State::Active}) {
        CHECK(send(fd,&state,1,MSG_NOSIGNAL)==1);
        bool seen=false;
        for (int i=0;i<30 && !seen;++i) {
            QDBusReply<int> status=QDBusConnection::sessionBus().call(call,QDBus::Block,300);
            seen=status.isValid() && status.value()==int(state);
            QThread::msleep(10);
        }
        CHECK(seen);
    }
    s.step=30;
    s.swipeToActivate=true;
    s.holdMs=400;
    s.exitArea=ExitArea::Anywhere;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
    expect(fd,s);
    s.light=false;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
    char byte;
    CHECK(ready(fd) && recv(fd,&byte,1,0)==0);
    close(fd);
    CHECK(ready(listener));
    fd=accept4(listener,nullptr,nullptr,SOCK_CLOEXEC);
    expect(fd,s);
    s.enabled=false;
    CHECK(s.save() && QProcess::execute(exe,{"--apply"})==0);
    CHECK(ready(fd) && recv(fd,&byte,1,0)==0);
    CHECK(agent.waitForFinished(2000) && !agent.exitCode());
    close(fd);
    close(listener);
}
