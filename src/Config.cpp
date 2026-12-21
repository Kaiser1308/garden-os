#include "Config.h"
#include <stdio.h>
#include <string.h>
namespace garden {
namespace {
bool copyStr(char* dst, size_t cap, const char* src) { // rejects (never truncates) over-long input
    const size_t n = strlen(src);
    if (n >= cap) return false;
    memcpy(dst, src, n + 1);
    return true;
}
// Printable text; UTF-8 bytes (>=0x80, Vietnamese) allowed; control chars rejected.
bool printable(const char* s) {
    for (; *s; ++s) { const unsigned char c = static_cast<unsigned char>(*s); if (c < 32 || c == 127) return false; }
    return true;
}
bool hasVisible(const char* s) { for (; *s; ++s) if (*s != ' ') return true; return false; }
bool validName(const char* s) { return s && strlen(s) <= kNameMax && printable(s) && hasVisible(s); }
bool validDesc(const char* s) { return !s || (strlen(s) <= kDescMax && printable(s)); }
bool validIcon(const char* s) {
    if (!s) return true;
    if (strlen(s) > kIconMax) return false;
    for (; *s; ++s) { const char c = *s; if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false; }
    return true;
}
bool sameId(const char* a, const char* b) { return a && b && strncmp(a, b, kIdLen) == 0; }
}

int channelGpio(uint8_t channel) { // the only place where a channel meets a pin number (LED bench: GPIO25/26)
    if (channel == 0) return 25;
    if (channel == 1) return 26;
    return -1;
}

bool MemoryIdAllocator::next(IdKind kind, uint32_t& out) {
    uint32_t& c = counter_[kind == IdKind::Device ? 0 : 1];
    if (c >= 999999u) return false;
    out = ++c;
    return true;
}

const DeviceConfig* ConfigManager::findDevice(const char* id) const {
    if (!id) return nullptr;
    for (uint8_t i = 0; i < state_.deviceCount; ++i) if (sameId(state_.devices[i].id, id)) return &state_.devices[i];
    return nullptr;
}
const ZoneConfig* ConfigManager::findZone(const char* id) const {
    if (!id) return nullptr;
    for (uint8_t i = 0; i < state_.zoneCount; ++i) if (sameId(state_.zones[i].id, id)) return &state_.zones[i];
    return nullptr;
}
int ConfigManager::channelOfZone(const ZoneConfig& z) const {
    const DeviceConfig* d = findDevice(z.deviceId);
    return d ? d->channel : -1;
}
bool ConfigManager::addObserver(ConfigObserver* o) {
    if (!o || observerCount_ >= kMaxObservers) return false;
    observers_[observerCount_++] = o;
    return true;
}
void ConfigManager::notifyZone(const char* zoneId) {
    for (uint8_t i = 0; i < observerCount_; ++i) observers_[i]->onZoneCritical(zoneId);
}
void ConfigManager::stopIfActiveOn(int channel) {
    if (channel >= 0 && engine_.activeZone() == channel) engine_.stop();
}
Status ConfigManager::commit(ConfigState& candidate) {
    if (state_.revision == UINT32_MAX) return Status::StorageError;
    for (uint8_t i = 0; i < observerCount_; ++i)
        if (!observers_[i]->beforeCommit()) return Status::StorageError;
    candidate.revision = state_.revision + 1;
    if (!storage_.save(candidate)) return Status::StorageError; // old config stays in force
    state_ = candidate;
    for (uint8_t i = 0; i < observerCount_; ++i) observers_[i]->onCommitted();
    return Status::Ok;
}

namespace {
Status checkDevice(const ConfigState& s, const DeviceInput& in, const char* selfId) {
    if (!validName(in.name)) return Status::InvalidPayload;
    if (channelGpio(in.channel) < 0) return Status::InvalidChannel;
    for (uint8_t i = 0; i < s.deviceCount; ++i)
        if (s.devices[i].channel == in.channel && !sameId(s.devices[i].id, selfId)) return Status::ChannelInUse;
    return Status::Ok;
}
Status checkZoneFields(const ZoneInput& in) {
    if (!validName(in.name) || !validDesc(in.description) || !validIcon(in.icon) || !in.deviceId) return Status::InvalidPayload;
    if (in.priority < kMinPriority || in.priority > kMaxPriority) return Status::InvalidPayload;
    if (in.defaultSec == 0 || in.defaultSec > in.maxSec || in.maxSec > kHardCapSec) return Status::InvalidDuration;
    if (in.dailyLimitSec < in.defaultSec || in.dailyLimitSec > kMaxDailyLimitSec) return Status::InvalidDuration;
    return Status::Ok;
}
void fillDevice(DeviceConfig& d, const DeviceInput& in) {
    copyStr(d.name, sizeof d.name, in.name); d.channel = in.channel; d.enabled = in.enabled;
}
void fillZone(ZoneConfig& z, const ZoneInput& in) {
    copyStr(z.name, sizeof z.name, in.name);
    copyStr(z.description, sizeof z.description, in.description ? in.description : "");
    copyStr(z.icon, sizeof z.icon, in.icon ? in.icon : "");
    copyStr(z.deviceId, sizeof z.deviceId, in.deviceId);
    z.enabled = in.enabled; z.defaultSec = in.defaultSec; z.maxSec = in.maxSec;
    z.dailyLimitSec = in.dailyLimitSec; z.priority = in.priority;
}
void makeId(char (&out)[kIdLen], const char* prefix, uint32_t n) { snprintf(out, kIdLen, "%s_%03u", prefix, static_cast<unsigned>(n)); }
uint32_t idNumber(const char* id, const char* prefix) { // 0 unless id is exactly what makeId() produces
    const size_t p = strlen(prefix); unsigned n = 0; char c[kIdLen];
    if (strncmp(id, prefix, p) != 0 || id[p] != '_' || sscanf(id + p + 1, "%u", &n) != 1 || n > 999999u) return 0;
    makeId(c, prefix, n);
    return sameId(c, id) ? n : 0;
}
}

namespace {
// Reject malformed UTF-8, overlong sequences, surrogates and C1 controls.
bool validControllerName(const char* name) {
    if (!validName(name)) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(name);
    while (*p) {
        const unsigned char lead = *p++;
        if (lead < 0x80) continue;
        if (lead < 0xc2 || lead > 0xf4) return false;
        if ((lead == 0xc2 && *p < 0xa0) || (lead == 0xe0 && *p < 0xa0) ||
            (lead == 0xed && *p >= 0xa0) || (lead == 0xf0 && *p < 0x90) ||
            (lead == 0xf4 && *p >= 0x90)) return false;
        const int count = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        for (int i = 0; i < count; ++i) if ((*p++ & 0xc0) != 0x80) return false;
    }
    return true;
}
}

Status ConfigManager::renameController(const char* name, uint32_t expectedRev) {
    if (expectedRev != revision()) return Status::RevisionConflict;
    if (!validControllerName(name)) return Status::InvalidPayload;
    if (!strcmp(name, state_.deviceName)) return Status::Ok;
    ConfigState candidate = state_;
    memset(candidate.deviceName, 0, sizeof candidate.deviceName);
    copyStr(candidate.deviceName, sizeof candidate.deviceName, name);
    return commit(candidate);
}

Status ConfigManager::restore(const ConfigState& s) {
    if (engine_.state() != State::Locked) return Status::Busy;
    uint32_t maxDev = 0, maxZone = 0;
    if (!memchr(s.deviceName, 0, sizeof s.deviceName) || !validControllerName(s.deviceName)) return Status::InvalidPayload;
    if (s.deviceCount > kMaxDevices || s.zoneCount > kMaxZones || s.revision == 0) return Status::InvalidPayload;
    auto termed = [](const char* p, size_t cap) { return memchr(p, 0, cap) != nullptr; };
    for (uint8_t i = 0; i < s.deviceCount; ++i) {
        const DeviceConfig& d = s.devices[i];
        if (!termed(d.id, kIdLen) || !termed(d.name, sizeof d.name) || idNumber(d.id, "dev") == 0) return Status::InvalidPayload;
        if (idNumber(d.id, "dev") > maxDev) maxDev = idNumber(d.id, "dev");
        if (!validName(d.name)) return Status::InvalidPayload;
        if (channelGpio(d.channel) < 0) return Status::InvalidChannel;
        for (uint8_t j = 0; j < i; ++j)
            if (sameId(s.devices[j].id, d.id) || s.devices[j].channel == d.channel) return Status::InvalidPayload;
    }
    for (uint8_t i = 0; i < s.zoneCount; ++i) {
        const ZoneConfig& z = s.zones[i];
        if (!termed(z.id, kIdLen) || !termed(z.deviceId, kIdLen) || !termed(z.name, sizeof z.name) ||
            !termed(z.description, sizeof z.description) || !termed(z.icon, sizeof z.icon) || idNumber(z.id, "zone") == 0)
            return Status::InvalidPayload;
        if (idNumber(z.id, "zone") > maxZone) maxZone = idNumber(z.id, "zone");
        ZoneInput in{z.name, z.description, z.icon, z.deviceId, z.enabled, z.defaultSec, z.maxSec, z.dailyLimitSec, z.priority};
        const Status f = checkZoneFields(in);
        if (f != Status::Ok) return f;
        bool bound = false;
        for (uint8_t d = 0; d < s.deviceCount; ++d) if (sameId(s.devices[d].id, z.deviceId)) bound = true;
        if (!bound) return Status::DeviceNotFound; // no dangling reference
        for (uint8_t j = 0; j < i; ++j)
            if (sameId(s.zones[j].id, z.id) || sameId(s.zones[j].deviceId, z.deviceId)) return Status::InvalidPayload;
    }
    state_ = s;
    ids_.raiseTo(IdKind::Device, maxDev); ids_.raiseTo(IdKind::Zone, maxZone);
    for (uint8_t i = 0; i < observerCount_; ++i) observers_[i]->onCommitted();
    return Status::Ok;
}

// ---- Devices ----
Status ConfigManager::createDevice(const DeviceInput& in, char (&outId)[kIdLen]) {
    Status s = checkDevice(state_, in, nullptr);
    if (s != Status::Ok) return s;
    if (state_.deviceCount >= kMaxDevices) return Status::LimitReached;
    uint32_t n;
    if (!ids_.next(IdKind::Device, n)) return Status::IdExhausted; // burned even if commit fails below
    ConfigState c = state_;
    DeviceConfig& d = c.devices[c.deviceCount++];
    memset(&d, 0, sizeof d);
    makeId(d.id, "dev", n); fillDevice(d, in);
    if (findDevice(d.id)) return Status::IdExhausted; // counter repeated itself: never save a duplicate
    s = commit(c);
    if (s == Status::Ok) memcpy(outId, d.id, kIdLen);
    return s;
}
Status ConfigManager::updateDevice(const char* id, const DeviceInput& in, uint32_t expectedRev) {
    if (expectedRev != state_.revision) return Status::RevisionConflict;
    const DeviceConfig* cur = findDevice(id);
    if (!cur) return Status::DeviceNotFound;
    Status s = checkDevice(state_, in, cur->id);
    if (s != Status::Ok) return s;
    const bool critical = cur->channel != in.channel || (cur->enabled && !in.enabled);
    ConfigState c = state_;
    fillDevice(c.devices[cur - state_.devices], in);
    if (critical) { // cancel tasks of every zone bound to this device, then stop; a failed commit never resumes
        for (uint8_t i = 0; i < state_.zoneCount; ++i)
            if (sameId(state_.zones[i].deviceId, cur->id)) notifyZone(state_.zones[i].id);
        stopIfActiveOn(cur->channel);
    }
    return commit(c);
}
Status ConfigManager::deleteDevice(const char* id, uint32_t expectedRev) {
    if (expectedRev != state_.revision) return Status::RevisionConflict;
    const DeviceConfig* cur = findDevice(id);
    if (!cur) return Status::DeviceNotFound;
    for (uint8_t i = 0; i < state_.zoneCount; ++i)
        if (sameId(state_.zones[i].deviceId, cur->id)) return Status::DeviceBound;
    ConfigState c = state_;
    const uint8_t idx = static_cast<uint8_t>(cur - state_.devices);
    const int channel = cur->channel;
    for (uint8_t i = idx; i + 1 < c.deviceCount; ++i) c.devices[i] = c.devices[i + 1];
    --c.deviceCount;
    stopIfActiveOn(channel);
    return commit(c);
}

// ---- Zones ----
Status ConfigManager::createZone(const ZoneInput& in, char (&outId)[kIdLen]) {
    Status s = checkZoneFields(in);
    if (s != Status::Ok) return s;
    if (!findDevice(in.deviceId)) return Status::DeviceNotFound;
    for (uint8_t i = 0; i < state_.zoneCount; ++i)
        if (sameId(state_.zones[i].deviceId, in.deviceId)) return Status::DeviceInUse;
    if (state_.zoneCount >= kMaxZones) return Status::LimitReached;
    uint32_t n;
    if (!ids_.next(IdKind::Zone, n)) return Status::IdExhausted;
    ConfigState c = state_;
    ZoneConfig& z = c.zones[c.zoneCount++];
    memset(&z, 0, sizeof z);
    makeId(z.id, "zone", n); fillZone(z, in);
    if (findZone(z.id)) return Status::IdExhausted;
    s = commit(c);
    if (s == Status::Ok) memcpy(outId, z.id, kIdLen);
    return s;
}
Status ConfigManager::updateZone(const char* id, const ZoneInput& in, uint32_t expectedRev) {
    if (expectedRev != state_.revision) return Status::RevisionConflict;
    const ZoneConfig* cur = findZone(id);
    if (!cur) return Status::ZoneNotFound;
    Status s = checkZoneFields(in);
    if (s != Status::Ok) return s;
    if (!findDevice(in.deviceId)) return Status::DeviceNotFound;
    for (uint8_t i = 0; i < state_.zoneCount; ++i)
        if (&state_.zones[i] != cur && sameId(state_.zones[i].deviceId, in.deviceId)) return Status::DeviceInUse;
    // Critical = binding, enable state, or any duration/budget limit. Name/description/icon/priority are cosmetic.
    const bool critical = !sameId(cur->deviceId, in.deviceId) || (cur->enabled && !in.enabled) ||
        cur->defaultSec != in.defaultSec || cur->maxSec != in.maxSec || cur->dailyLimitSec != in.dailyLimitSec;
    const int oldChannel = channelOfZone(*cur);
    ConfigState c = state_;
    fillZone(c.zones[cur - state_.zones], in);
    if (critical) { notifyZone(cur->id); stopIfActiveOn(oldChannel); }
    return commit(c);
}
Status ConfigManager::deleteZone(const char* id, uint32_t expectedRev) {
    if (expectedRev != state_.revision) return Status::RevisionConflict;
    const ZoneConfig* cur = findZone(id);
    if (!cur) return Status::ZoneNotFound;
    const int channel = channelOfZone(*cur);
    const uint8_t idx = static_cast<uint8_t>(cur - state_.zones);
    ConfigState c = state_;
    for (uint8_t i = idx; i + 1 < c.zoneCount; ++i) c.zones[i] = c.zones[i + 1];
    --c.zoneCount;
    notifyZone(cur->id);
    stopIfActiveOn(channel);
    return commit(c);
}

Status ConfigManager::startZone(const char* zoneId, uint32_t seconds, uint32_t now) {
    const ZoneConfig* z = findZone(zoneId);
    if (!z) return Status::ZoneNotFound;
    if (!z->enabled) return Status::ZoneDisabled;
    const DeviceConfig* d = findDevice(z->deviceId);
    if (!d) return Status::DeviceNotFound;
    if (!d->enabled) return Status::DeviceDisabled;
    if (seconds == 0) seconds = z->defaultSec;
    if (seconds > z->maxSec) return Status::InvalidDuration;
    switch (engine_.start(d->channel, seconds, now)) {
        case Result::Ok: return Status::Ok;
        case Result::Locked: return Status::SystemLocked;
        case Result::Busy: return Status::Busy;
        case Result::InvalidDuration: return Status::InvalidDuration;
        default: return Status::InvalidChannel;
    }
}
}
