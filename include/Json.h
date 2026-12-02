#pragma once
// M6: tiny bounded JSON helpers. No heap, no recursion. Request side parses ONE flat object (string / unsigned integer /
// bool values only); anything else is rejected as malformed. Response side is a bounded writer that flags overflow.
#include <stddef.h>
#include <stdint.h>
#include <string.h>
namespace garden {

enum class JsonType : uint8_t { String, Number, Bool };
struct JsonField { char key[24]; JsonType type; char str[72]; uint32_t num; bool b; };

class JsonObject {
public:
    static constexpr size_t kMaxFields = 12;
    // false on any syntax error, duplicate key, nesting, negative/float number, overflow, control char, trailing data.
    bool parse(const char* s, size_t n);
    const JsonField* get(const char* key) const;
    size_t size() const { return n_; }
private:
    JsonField f_[kMaxFields]; size_t n_ = 0;
};

class JsonOut {
public:
    JsonOut(char* buf, size_t cap) : b_(buf), cap_(cap) { if (cap_) b_[0] = 0; }
    void raw(const char* s);
    void ch(char c);
    void str(const char* s);          // quoted + escaped
    void num(uint32_t v);
    void boolean(bool v) { raw(v ? "true" : "false"); }
    void null() { raw("null"); }
    void key(const char* k) { sep(); str(k); ch(':'); first_ = true; }
    void beginObj() { sepIfNeeded(); ch('{'); first_ = true; }
    void endObj() { ch('}'); first_ = false; }
    void beginArr() { sepIfNeeded(); ch('['); first_ = true; }
    void endArr() { ch(']'); first_ = false; }
    // convenience: "k":value pairs
    void kv(const char* k, const char* v) { key(k); str(v); first_ = false; }
    void kv(const char* k, uint32_t v) { key(k); num(v); first_ = false; }
    void kvBool(const char* k, bool v) { key(k); boolean(v); first_ = false; }
    void kvNull(const char* k) { key(k); null(); first_ = false; }
    bool overflowed() const { return over_; }
    size_t size() const { return len_; }
private:
    char* b_; size_t cap_, len_ = 0; bool over_ = false, first_ = true;
    void sep() { if (!first_) ch(','); first_ = false; }
    void sepIfNeeded() { if (!first_) ch(','); first_ = true; }
};
}
