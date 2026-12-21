// Shared fake gateway fixtures are defined by test_gateway.cpp.
#include <future>
#include <mutex>
struct LoginMutex : Lockable {
    std::mutex mutex;
    void lock() override { mutex.lock(); }
    void unlock() override { mutex.unlock(); }
};
struct PausedHash : Hash {
    std::promise<void> entered, resume;
    CryptoResult hash(const uint8_t salt[16], uint32_t it, const char* pw, uint8_t out[32]) override {
        entered.set_value();
        assert(resume.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        return Hash::hash(salt, it, pw, out);
    }
};

static void provisioningCases() {
    Env seed;
    const char* names[] = {"a", "b", "c", "d"};
    for (auto name : names)
        assert(seed.auth.addUser(name, "another-pass", name[0]=='d' ? Role::Admin : Role::Operator) == Status::Ok);
    AuthState s;
    assert(seed.as.load(s) == LoadResult::Ok);
    s.users[3].role = static_cast<uint8_t>(Role::Operator);
    struct Legacy { uint32_t count; AuthUser users[4]; } legacy = {};
    legacy.count = 4;
    memcpy(legacy.users, s.users, sizeof legacy.users);
    Env x;
    DurableObject<Legacy> old(x.blob, "auth", 0x47415554u);
    assert(old.save(legacy));
    assert(x.as.load(s) == LoadResult::Ok && x.auth.restore(s) == Status::Ok);
    assert(!provisioned(true, x.auth, true));
    assert(x.auth.addUser("a", "another-pass", Role::Admin) == Status::InvalidPayload);
    assert(x.auth.addUser("extra", "another-pass", Role::Operator) == Status::LimitReached);
    x.blob.failWrite = true;
    assert(x.auth.addUser("owner", "another-pass", Role::Admin) == Status::StorageError);
    assert(!x.auth.hasAdmin() && x.auth.userCount() == 4);
    x.blob.failWrite = false;
    assert(provisionUser(x.auth,x.hh,x.lk,"owner","another-pass",Role::Admin,&x.e) == Status::Ok);
    assert(x.auth.addUser("more", "another-pass", Role::Admin) == Status::LimitReached);
    Env torn;
    torn.blob.m = x.blob.m;
    torn.blob.m.at("auth.b").pop_back();
    assert(torn.as.load(s) == LoadResult::Ok && torn.auth.restore(s) == Status::Ok);
    assert(!provisioned(true,torn.auth,true) && !memcmp(s.users, legacy.users, sizeof legacy.users));
    assert(torn.auth.addUser("owner", "another-pass", Role::Admin) == Status::Ok);
    Env boot;
    boot.blob.m = torn.blob.m;
    assert(boot.as.load(s) == LoadResult::Ok && boot.auth.restore(s) == Status::Ok);
    assert(s.count == 5 && !memcmp(s.users,legacy.users,sizeof legacy.users));
    assert(provisioned(true,boot.auth,true) && !provisioned(false,boot.auth,true) && !provisioned(true,boot.auth,false));
    for (auto& u : s.users) {
        char token[33]; Role role;
        assert(boot.auth.login(u.name,"another-pass",100,token,role)==Status::Ok);
        assert(role == (!strcmp(u.name,"owner") ? Role::Admin : Role::Operator));
        boot.auth.logout(token);
    }
    PASS("legacy four operators survive torn append, explicit admin retry and reboot");
    Env bad;
    DurableObject<Legacy> invalid(bad.blob, "auth", 0x47415554u);
    legacy.users[1].role = 0xff;
    assert(invalid.save(legacy));
    const auto before = bad.blob.m;
    assert(bad.as.load(s) == LoadResult::Corrupt);
    assert(bad.auth.addUser("owner","another-pass",Role::Admin)==Status::StorageError);
    assert(bad.blob.m == before && !bad.auth.hasAdmin());
    PASS("invalid accounts with correct CRC cannot be overwritten");

    Env y;
    PausedHash pending;
    LoginMutex lock;
    auto add = std::async(std::launch::async,[&] {
        return provisionUser(y.auth,pending,lock,"owner","another-pass",Role::Admin,&y.e);
    });
    pending.entered.get_future().wait();
    y.e.unlock();
    pending.resume.set_value();
    assert(add.get()==Status::Busy && y.blob.m.empty() && !y.auth.hasAdmin());
    PASS("unlock during provisioning prevents commit");

    Env z;
    assert(z.auth.addUser("a","another-pass",Role::Admin)==Status::Ok);
    assert(z.auth.addUser("b","another-pass",Role::Operator)==Status::Ok);
    assert(z.sup.unlock(0) == Status::Ok);
    assert(z.e.start(0,5,0)==Result::Ok && z.f.on[0]);
    PausedHash slow;
    ApiGateway first(z.api,z.auth,slow,lock), second(z.api,z.auth,z.hh,lock);
    static uint32_t now;
    now = 100;
    first.setLoginClock([] { return now; });
    second.setLoginClock([] { return now; });
    auto login = [&](ApiGateway& gateway, const char* name) {
        const auto body = loginBody(name,"another-pass");
        ApiRequest req{"POST","/api/v1/auth/login",nullptr,body.c_str(),body.size(),nullptr};
        ApiResponse r;
        gateway.handle(req,now,r);
        assert(r.status==200);
        const std::string json = r.body;
        return json.substr(json.find("\"token\":\"")+9,32);
    };
    auto admin = std::async(std::launch::async,[&] { return login(first,"a"); });
    slow.entered.get_future().wait();
    now = 101;
    const auto op = login(second,"b");
    ApiRequest stop{"POST","/api/v1/system/stop",nullptr,nullptr,0,op.c_str()};
    ApiResponse r;
    second.handle(stop,++now,r);
    assert(r.status==200 && z.f.allInactive() && z.e.state()==State::Locked);
    ++now;
    slow.resume.set_value();
    const auto owner = admin.get();
    assert(z.auth.check(op.c_str(),now)==Role::Operator && z.auth.check(owner.c_str(),now)==Role::Admin);
    PASS("STOP completes during paused login and reverse completion preserves both sessions");
}
