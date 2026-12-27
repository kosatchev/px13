struct Fake {
    State s=stock;
    int failures=0,writes=0,staged=0,fail=0,unplug=0;
    bool ac=true;
    std::optional<Record> r;
    void change() {
        writes++;
        if (unplug==writes) ac=!ac;
        if (failures>0) {--failures; throw TransientWrite("сбой сброса");}
        if (fail==writes) throw TransientWrite("сбой");
    }
    void mode(std::string m) {change();s.mode=m;}
    void od(std::string v) {
        CHECK(s.mode=="manual");
        change();
        if (v=="r") staged=2900;
        else if (v=="c") {CHECK(staged); s.high=staged; staged=0;}
        else {CHECK(v.starts_with("s 1 ")); staged=std::stoi(v.substr(4));}
    }
    auto load() {return r;}
    void (*onActive)()=nullptr;
    void save(Record next) {
        r=next;
        if (next.phase==active && onActive) {
            onActive();
            onActive=nullptr;
        }
    }
    void clear() {r.reset();}
    std::string id(){return "card";}
    State (*readState)()=nullptr;
    State state(){return readState ? readState() : s;}
    bool (*readAc)()=nullptr;
    bool online(){return readAc ? readAc() : ac;}
};
