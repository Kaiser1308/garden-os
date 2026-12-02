#include "Json.h"
namespace garden {
namespace {
struct Cur { const char* s; size_t n, i; };
void ws(Cur& c) { while (c.i < c.n && (c.s[c.i] == ' ' || c.s[c.i] == '\t' || c.s[c.i] == '\n' || c.s[c.i] == '\r')) ++c.i; }
int hex(char ch) { if (ch >= '0' && ch <= '9') return ch - '0'; if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10; if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10; return -1; }
bool put(char* out, size_t cap, size_t& len, char ch) { if (len + 1 >= cap) return false; out[len++] = ch; return true; }
bool parseString(Cur& c, char* out, size_t cap) {
    if (c.i >= c.n || c.s[c.i] != '"') return false;
    ++c.i; size_t len = 0;
    while (c.i < c.n) {
        const unsigned char ch = static_cast<unsigned char>(c.s[c.i++]);
        if (ch == '"') { out[len] = 0; return true; }
        if (ch < 0x20) return false;                       // raw control chars (incl. NUL) are invalid
        if (ch != '\\') { if (!put(out, cap, len, static_cast<char>(ch))) return false; continue; }
        if (c.i >= c.n) return false;
        const char e = c.s[c.i++]; char r = 0;
        switch (e) {
            case '"': r = '"'; break; case '\\': r = '\\'; break; case '/': r = '/'; break;
            case 'b': r = '\b'; break; case 'f': r = '\f'; break; case 'n': r = '\n'; break;
            case 'r': r = '\r'; break; case 't': r = '\t'; break;
            case 'u': {
                if (c.i + 4 > c.n) return false;
                uint32_t cp = 0;
                for (int k = 0; k < 4; ++k) { const int h = hex(c.s[c.i++]); if (h < 0) return false; cp = cp * 16 + static_cast<uint32_t>(h); }
                if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF)) return false; // no NUL, no surrogates
                if (cp < 0x80) { if (!put(out, cap, len, static_cast<char>(cp))) return false; }
                else if (cp < 0x800) { if (!put(out, cap, len, static_cast<char>(0xC0 | (cp >> 6))) || !put(out, cap, len, static_cast<char>(0x80 | (cp & 0x3F)))) return false; }
                else if (!put(out, cap, len, static_cast<char>(0xE0 | (cp >> 12))) || !put(out, cap, len, static_cast<char>(0x80 | ((cp >> 6) & 0x3F))) || !put(out, cap, len, static_cast<char>(0x80 | (cp & 0x3F)))) return false;
                continue;
            }
            default: return false;
        }
        if (!put(out, cap, len, r)) return false;
    }
    return false; // unterminated
}
}

bool JsonObject::parse(const char* s, size_t n) {
    n_ = 0;
    if (!s) return false;
    Cur c{s, n, 0};
    ws(c);
    if (c.i >= c.n || c.s[c.i++] != '{') return false;
    ws(c);
    if (c.i < c.n && c.s[c.i] == '}') { ++c.i; ws(c); return c.i == c.n; }
    for (;;) {
        if (n_ >= kMaxFields) return false;
        JsonField& f = f_[n_]; memset(&f, 0, sizeof f);
        ws(c);
        if (!parseString(c, f.key, sizeof f.key) || !f.key[0]) return false;
        for (size_t k = 0; k < n_; ++k) if (strcmp(f_[k].key, f.key) == 0) return false; // duplicate key
        ws(c);
        if (c.i >= c.n || c.s[c.i++] != ':') return false;
        ws(c);
        if (c.i >= c.n) return false;
        const char ch = c.s[c.i];
        if (ch == '"') { f.type = JsonType::String; if (!parseString(c, f.str, sizeof f.str)) return false; }
        else if (ch == 't' || ch == 'f') {
            const char* lit = ch == 't' ? "true" : "false"; const size_t L = strlen(lit);
            if (c.i + L > c.n || strncmp(c.s + c.i, lit, L) != 0) return false;
            c.i += L; f.type = JsonType::Bool; f.b = ch == 't';
        } else if (ch >= '0' && ch <= '9') {
            const size_t start = c.i; uint64_t v = 0;
            while (c.i < c.n && c.s[c.i] >= '0' && c.s[c.i] <= '9') { v = v * 10 + static_cast<uint64_t>(c.s[c.i++] - '0'); if (v > 0xFFFFFFFFull) return false; }
            if (c.s[start] == '0' && c.i - start > 1) return false;                 // no leading zeros
            if (c.i < c.n && (c.s[c.i] == '.' || c.s[c.i] == 'e' || c.s[c.i] == 'E')) return false; // integers only
            f.type = JsonType::Number; f.num = static_cast<uint32_t>(v);
        } else return false; // null, negative, nested object/array...
        ++n_;
        ws(c);
        if (c.i >= c.n) return false;
        const char d = c.s[c.i++];
        if (d == '}') { ws(c); return c.i == c.n; }
        if (d != ',') return false;
    }
}
const JsonField* JsonObject::get(const char* key) const {
    for (size_t i = 0; i < n_; ++i) if (strcmp(f_[i].key, key) == 0) return &f_[i];
    return nullptr;
}

void JsonOut::ch(char c) { if (len_ + 1 < cap_) { b_[len_++] = c; b_[len_] = 0; } else over_ = true; }
void JsonOut::raw(const char* s) { for (; *s; ++s) ch(*s); }
void JsonOut::num(uint32_t v) { char t[11]; int n = 0; do { t[n++] = static_cast<char>('0' + v % 10); v /= 10; } while (v); while (n) ch(t[--n]); }
void JsonOut::str(const char* s) {
    ch('"');
    for (; *s; ++s) {
        const unsigned char c = static_cast<unsigned char>(*s);
        if (c == '"' || c == '\\') { ch('\\'); ch(static_cast<char>(c)); }
        else if (c < 0x20) { static const char* H = "0123456789abcdef"; raw("\\u00"); ch(H[c >> 4]); ch(H[c & 15]); }
        else ch(static_cast<char>(c));
    }
    ch('"');
}
}
