struct Fake {
    State s=stock;
    int writes=0,staged=0,fail=0,unplug=0;
    bool ac=true;
    std::optional<Record> r;
    void change() {
        writes++;
        if (unplug==writes) ac=false;
        if (fail==writes) throw std::runtime_error("сбой");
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
    void save(Record next) {r=next;}
    void clear() {r.reset();}
    std::string id(){return "card";}
    State state(){return s;}
    bool online(){return ac;}
};
