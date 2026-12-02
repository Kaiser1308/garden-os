#include "IrrigationEngine.h"
#include <cassert>
#include <cstdio>
using namespace garden;
struct Fake : Output {
    bool a=false,b=false;
    void allOff() override {a=b=false;}
    bool allInactive() const override { return !a && !b; }
    void energize(uint8_t z) override { assert(!a&&!b); assert(z<2); if(z==0)a=true;else b=true; }
};
int main() {
    Fake f; IrrigationEngine e(f);
    int count=0;
    auto pass=[&](const char* name){++count;printf("PASS %s\n",name);};
    f.a=true; e.begin(); assert(!f.a&&!f.b&&e.state()==State::Locked); pass("boot defaults off and locked");
    assert(e.start(0,5,0)==Result::Locked); pass("locked rejects start");
    e.unlock(); assert(e.start(0,5,100)==Result::Ok&&f.a&&!f.b); pass("start zone A");
    assert(e.start(1,5,101)==Result::Busy&&f.a&&!f.b); assert(e.start(0,5,102)==Result::Busy); pass("reject concurrent and duplicate starts");
    e.tick(5099); assert(f.a&&e.remainingMs(5099)==1); e.tick(5100); assert(!f.a&&!f.b&&e.state()==State::Idle); pass("exact deadline shuts off");
    assert(e.start(1,60,6000)==Result::Ok&&!f.a&&f.b); e.stop(); assert(!f.b&&e.state()==State::Idle); pass("manual stop and upper duration limit");
    assert(e.start(2,5,0)==Result::InvalidZone); assert(e.start(0,0,0)==Result::InvalidDuration); assert(e.start(0,61,0)==Result::InvalidDuration); assert(e.start(0,UINT32_MAX,0)==Result::InvalidDuration); pass("invalid inputs rejected");
    e.start(1,5,0); e.lock(); e.stop(); assert(!f.b&&e.state()==State::Locked); e.unlock(); assert(e.state()==State::Idle&&!f.a&&!f.b); pass("lock dominates stop and unlock does not resume");
    const uint32_t t=UINT32_MAX-500; assert(e.start(0,1,t)==Result::Ok); e.tick(t+999u); assert(f.a); e.tick(t+1000u); assert(!f.a&&e.state()==State::Idle); pass("millis rollover");
    e.start(1,5,0); e.begin(); assert(e.state()==State::Locked&&!f.b); pass("restart cancels session");
    e.unlock(); e.start(0,1,0); e.unlock(); assert(f.a&&e.state()==State::Running); e.tick(100000); assert(!f.a); pass("unlock while running is no-op; late tick closes");
    printf("%d/11 passed\n",count);
}
