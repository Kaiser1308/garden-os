#include "Http.h"
#include <stdio.h>
#include <string.h>
namespace garden {
namespace {
char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }
bool ieq(const char* a, size_t an, const char* lit) { // case-insensitive equality with a lowercase literal
    const size_t ln = strlen(lit); if (an != ln) return false;
    for (size_t i = 0; i < ln; ++i) if (lower(a[i]) != lit[i]) return false;
    return true;
}
bool ieqPrefix(const char* a, size_t an, const char* lit) { const size_t ln = strlen(lit); if (an < ln) return false; for (size_t i = 0; i < ln; ++i) if (lower(a[i]) != lit[i]) return false; return true; }
bool tokenChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'; }
bool isHex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
}

void HttpRequestParser::reset(uint32_t now) {
    state_ = HttpState::Head; err_ = 0; start_ = last_ = now; headLen_ = 0; bodyLen_ = 0; want_ = 0; hasQuery_ = false;
    method_[0] = path_[0] = query_[0] = token_[0] = buffer_[0] = 0;
}

HttpState HttpRequestParser::poll(uint32_t now) {
    if ((state_ == HttpState::Head || state_ == HttpState::Body) && (now - start_ >= kHttpTotalMs || now - last_ >= kHttpIdleMs)) fail(408);
    return state_;
}

HttpState HttpRequestParser::feed(const uint8_t* d, size_t n, uint32_t now) {
    if (poll(now) == HttpState::Error) return state_;
    if (n) last_ = now;
    for (size_t i = 0; i < n && state_ != HttpState::Done && state_ != HttpState::Error; ++i) {
        const char c = static_cast<char>(d[i]);
        if (state_ == HttpState::Head) {
            if (headLen_ >= kHttpHeadMax) { fail(headLen_ > 0 && !memchr(buffer_, '\n', headLen_) ? 414 : 431); break; }
            if (c == '\n' && (headLen_ == 0 || buffer_[headLen_ - 1] != '\r')) { fail(400); break; } // bare LF: reject now, do not wait for a timeout
            buffer_[headLen_++] = c;
            if (headLen_ >= 4 && memcmp(buffer_ + headLen_ - 4, "\r\n\r\n", 4) == 0) {
                buffer_[headLen_] = 0;
                if (!parseHead()) break;
                buffer_[0] = 0; // Header fields now live in their bounded destinations.
                if (want_ == 0) state_ = HttpState::Done; else state_ = HttpState::Body;
            }
        } else if (state_ == HttpState::Body) {
            const size_t remaining = want_ - bodyLen_;
            const size_t count = n - i < remaining ? n - i : remaining;
            memcpy(buffer_ + bodyLen_, d + i, count);
            bodyLen_ += count;
            i += count - 1;
            if (bodyLen_ >= want_) { buffer_[bodyLen_] = 0; state_ = HttpState::Done; }
        }
    }
    return state_;
}

bool HttpRequestParser::parseHead() {
    // Strict line endings: every CR must be followed by LF and every LF preceded by CR; no other control bytes.
    for (size_t i = 0; i < headLen_; ++i) {
        const unsigned char c = static_cast<unsigned char>(buffer_[i]);
        if (c == '\r') { if (i + 1 >= headLen_ || buffer_[i + 1] != '\n') return fail(400); }
        else if (c == '\n') { if (i == 0 || buffer_[i - 1] != '\r') return fail(400); }
        else if (c < 0x20 || c == 0x7F) return fail(400);
    }
    const char* p = buffer_; const char* end = buffer_ + headLen_;
    const char* eol = strstr(p, "\r\n");
    if (!eol || eol == p) return fail(400);
    // ---- request line: METHOD SP target SP HTTP/1.x
    const char* sp1 = static_cast<const char*>(memchr(p, ' ', static_cast<size_t>(eol - p)));
    if (!sp1 || sp1 == p) return fail(400);
    const size_t ml = static_cast<size_t>(sp1 - p);
    if (ml > 7) return fail(400);
    for (size_t i = 0; i < ml; ++i) if (p[i] < 'A' || p[i] > 'Z') return fail(400);
    memcpy(method_, p, ml); method_[ml] = 0;
    const char* tgt = sp1 + 1;
    const char* sp2 = static_cast<const char*>(memchr(tgt, ' ', static_cast<size_t>(eol - tgt)));
    if (!sp2 || sp2 == tgt) return fail(400);
    const size_t tl = static_cast<size_t>(sp2 - tgt);
    if (tgt[0] != '/') return fail(400);
    for (size_t i = 0; i < tl; ++i) if (tgt[i] == '#' ) return fail(400);
    const char* q = static_cast<const char*>(memchr(tgt, '?', tl));
    const size_t pl = q ? static_cast<size_t>(q - tgt) : tl;
    if (pl > kHttpPathMax) return fail(414);
    memcpy(path_, tgt, pl); path_[pl] = 0;
    if (q) { const size_t ql = tl - pl - 1; if (ql > kHttpQueryMax) return fail(414); memcpy(query_, q + 1, ql); query_[ql] = 0; hasQuery_ = ql > 0; }
    const char* ver = sp2 + 1; const size_t vl = static_cast<size_t>(eol - ver);
    if (vl < 8 || strncmp(ver, "HTTP/", 5) != 0) return fail(400);
    if (!(vl == 8 && (strncmp(ver, "HTTP/1.1", 8) == 0 || strncmp(ver, "HTTP/1.0", 8) == 0))) return fail(505);
    const bool known = !strcmp(method_, "GET") || !strcmp(method_, "POST") || !strcmp(method_, "PUT") || !strcmp(method_, "DELETE");
    // ---- headers
    bool haveCL = false, haveAuth = false, jsonCT = false; uint64_t cl = 0;
    p = eol + 2;
    while (p < end) {
        eol = strstr(p, "\r\n");
        if (!eol) return fail(400);
        if (eol == p) break; // blank line: end of head
        if (*p == ' ' || *p == '\t') return fail(400); // obsolete folding
        const char* colon = static_cast<const char*>(memchr(p, ':', static_cast<size_t>(eol - p)));
        if (!colon || colon == p) return fail(400);
        const size_t nl = static_cast<size_t>(colon - p);
        for (size_t i = 0; i < nl; ++i) if (!tokenChar(p[i])) return fail(400); // also rejects "Name : value"
        const char* v = colon + 1; const char* ve = eol;
        while (v < ve && (*v == ' ' || *v == '\t')) ++v;
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) --ve;
        const size_t vn = static_cast<size_t>(ve - v);
        if (ieq(p, nl, "content-length")) {
            if (haveCL) return fail(400);                  // duplicate: request-smuggling guard
            if (vn == 0 || vn > 10) return fail(400);
            cl = 0; for (size_t i = 0; i < vn; ++i) { if (v[i] < '0' || v[i] > '9') return fail(400); cl = cl * 10 + static_cast<uint64_t>(v[i] - '0'); }
            haveCL = true;
        } else if (ieq(p, nl, "transfer-encoding")) return fail(501);
        else if (ieq(p, nl, "expect")) return fail(417);
        else if (ieq(p, nl, "content-type")) {
            jsonCT = ieqPrefix(v, vn, "application/json");
            if (jsonCT) { size_t k = 16; while (k < vn && (v[k] == ' ' || v[k] == '\t')) ++k; jsonCT = (k == vn || v[k] == ';'); }
        }
        else if (ieq(p, nl, "authorization")) {
            if (haveAuth) return fail(400);
            haveAuth = true; token_[0] = 0;
            if (ieqPrefix(v, vn, "bearer ") && vn == 7 + 32) {
                bool ok = true; for (size_t i = 0; i < 32; ++i) if (!isHex(v[7 + i])) ok = false;
                if (ok) { memcpy(token_, v + 7, 32); token_[32] = 0; }
            }
        }
        p = eol + 2;
    }
    if (!known) { // syntactically valid but unsupported method (HEAD, PATCH, OPTIONS...)
        for (size_t i = 0; i < ml; ++i) if (method_[i] < 'A' || method_[i] > 'Z') return fail(400);
        return fail(405);
    }
    if (cl > kApiBodyMax) return fail(413);
    want_ = static_cast<size_t>(cl);
    if (want_ > 0 && !jsonCT) return fail(415);
    return true;
}

const char* httpReason(int s) {
    switch (s) {
        case 200: return "OK"; case 201: return "Created"; case 202: return "Accepted";
        case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden"; case 404: return "Not Found";
        case 405: return "Method Not Allowed"; case 408: return "Request Timeout"; case 409: return "Conflict"; case 413: return "Payload Too Large";
        case 414: return "URI Too Long"; case 415: return "Unsupported Media Type"; case 417: return "Expectation Failed"; case 422: return "Unprocessable Entity";
        case 429: return "Too Many Requests"; case 431: return "Request Header Fields Too Large"; case 500: return "Internal Server Error";
        case 501: return "Not Implemented"; case 503: return "Service Unavailable"; case 505: return "HTTP Version Not Supported";
        default: return "Error";
    }
}

size_t httpFormat(int status, const char* body, size_t bodyLen, char* out, size_t cap) {
    const int h = snprintf(out, cap, "HTTP/1.1 %d %s\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: %u\r\nConnection: close\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n%s\r\n", status, httpReason(status), static_cast<unsigned>(bodyLen),
        status == 405 ? "Allow: GET, POST, PUT, DELETE\r\n" : "");
    if (h < 0 || static_cast<size_t>(h) + bodyLen >= cap) return 0;
    memcpy(out + h, body, bodyLen); out[h + bodyLen] = 0;
    return static_cast<size_t>(h) + bodyLen;
}

size_t httpFormatError(int status, char* out, size_t cap) {
    const char* code = "INVALID_PAYLOAD"; const char* msg = "Yêu cầu không hợp lệ";
    switch (status) {
        case 405: code = "METHOD_NOT_ALLOWED"; msg = "Phương thức không được hỗ trợ"; break;
        case 408: code = "REQUEST_TIMEOUT"; msg = "Hết thời gian chờ yêu cầu"; break;
        case 413: code = "PAYLOAD_TOO_LARGE"; msg = "Nội dung quá lớn"; break;
        case 414: code = "URI_TOO_LONG"; msg = "Đường dẫn quá dài"; break;
        case 415: code = "UNSUPPORTED_MEDIA_TYPE"; msg = "Cần Content-Type application/json"; break;
        case 417: code = "EXPECTATION_FAILED"; msg = "Không hỗ trợ Expect"; break;
        case 431: code = "HEADERS_TOO_LARGE"; msg = "Tiêu đề quá lớn"; break;
        case 501: code = "NOT_IMPLEMENTED"; msg = "Không hỗ trợ Transfer-Encoding"; break;
        case 503: code = "BUSY"; msg = "Đang đăng nhập, vui lòng thử lại"; break;
        case 505: code = "HTTP_VERSION"; msg = "Phiên bản HTTP không được hỗ trợ"; break;
        default: break;
    }
    char body[200];
    const int n = snprintf(body, sizeof body, "{\"success\":false,\"data\":null,\"error\":{\"code\":\"%s\",\"message\":\"%s\"}}", code, msg);
    return httpFormat(status, body, n > 0 ? static_cast<size_t>(n) : 0, out, cap);
}

void HttpExchange::begin(uint32_t now) { parser_.reset(now); pendingLogin_ = false; ready_ = false; outLen_ = 0; tailLen_ = 0; }

void HttpExchange::finish(uint32_t now) {
    if (parser_.state() == HttpState::Error) outLen_ = httpFormatError(parser_.errorStatus(), parser_.buffer_, sizeof parser_.buffer_);
    else if (page_ && !strcmp(parser_.method(), "GET") && !strcmp(parser_.path(), "/")) {
        tailLen_ = pageLen_;
        outLen_ = static_cast<size_t>(snprintf(parser_.buffer_, sizeof parser_.buffer_, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %u\r\nConnection: close\r\n"
            "Cache-Control: no-cache\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
            "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n\r\n",
            static_cast<unsigned>(pageLen_)));
    } else {
        ApiRequest req{parser_.method(), parser_.path(), parser_.query(), parser_.bodyLen() ? parser_.body() : nullptr, parser_.bodyLen(), parser_.token()};
        api_.handle(req, now, apiResp_);
        // Formatting a short response need not overwrite a long login body.
        if (!strcmp(req.path, "/api/v1/auth/login")) memset(parser_.buffer_, 0, sizeof parser_.buffer_);
        outLen_ = httpFormat(apiResp_.status, apiResp_.body, strlen(apiResp_.body), parser_.buffer_, sizeof parser_.buffer_);
        if (outLen_ == 0) outLen_ = httpFormatError(500, parser_.buffer_, sizeof parser_.buffer_);
    }
    ready_ = true;
}

void HttpExchange::dispatchLogin(uint32_t now) {
    if (!pendingLogin_) return;
    pendingLogin_ = false;
    finish(now);
}

bool HttpExchange::feed(const uint8_t* d, size_t n, uint32_t now, HttpDispatch mode) {
    if (pendingLogin_) return false;
    if (ready_) return true;
    const HttpState s = parser_.feed(d, n, now);
    if (s == HttpState::Done && mode != HttpDispatch::Inline) {
        const bool post = !strcmp(parser_.method(), "POST");
        if (mode == HttpDispatch::DeferLogin && post && !strcmp(parser_.path(), "/api/v1/auth/login")) {
            pendingLogin_ = true;
            return false;
        }
        if (mode == HttpDispatch::StopOnly && !(post && !strcmp(parser_.path(), "/api/v1/system/stop"))) {
            memset(parser_.buffer_, 0, sizeof parser_.buffer_);
            outLen_ = httpFormatError(503, parser_.buffer_, sizeof parser_.buffer_);
            ready_ = true;
            return true;
        }
    }
    if (s == HttpState::Done || s == HttpState::Error) finish(now);
    return ready_;
}
bool HttpExchange::poll(uint32_t now) {
    if (ready_) return true;
    const HttpState s = parser_.poll(now);
    if (s == HttpState::Error) finish(now);
    return ready_;
}
}
