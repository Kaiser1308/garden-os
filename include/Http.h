#pragma once
// M6b: strict, bounded HTTP/1.1 request parser + response formatter + exchange glue to ApiService.
// Transport-agnostic and non-blocking: the socket layer feeds bytes and polls for timeouts, so a slow or malicious
// client can never block the main loop (safety path). One request per connection, always "Connection: close".
// Trusted-LAN HTTP only (no TLS, no CORS headers, same-origin UI). Never expose to the public Internet.
#include "Api.h"
namespace garden {

constexpr size_t kHttpHeadMax = 1536;      // request line + headers
constexpr size_t kHttpPathMax = 95;        // matches ApiService path buffer
constexpr size_t kHttpQueryMax = 127;
constexpr uint32_t kHttpIdleMs = 2000;     // no bytes for this long => 408
constexpr uint32_t kHttpTotalMs = 5000;    // whole request must arrive within this => 408

enum class HttpState : uint8_t { Head, Body, Done, Error };

class HttpRequestParser {
public:
    void reset(uint32_t now);
    // Consume received bytes (any chunking, even one byte at a time). Bytes after a complete request are ignored.
    HttpState feed(const uint8_t* data, size_t n, uint32_t now);
    // Call regularly while waiting: slow clients become Error(408).
    HttpState poll(uint32_t now);
    HttpState state() const { return state_; }
    int errorStatus() const { return err_; }
    // Valid when state() == Done.
    const char* method() const { return method_; }
    const char* path() const { return path_; }
    const char* query() const { return hasQuery_ ? query_ : nullptr; }
    const char* body() const { return buffer_; }
    size_t bodyLen() const { return bodyLen_; }
    const char* token() const { return token_[0] ? token_ : nullptr; } // Bearer token if it has the exact 32-hex shape
private:
    HttpState state_ = HttpState::Head; int err_ = 0;
    uint32_t start_ = 0, last_ = 0;
    friend class HttpExchange; // Formats its response in the buffer after the handler consumes the request.
    static_assert(kApiBodyMax >= kHttpHeadMax && kApiBodyMax >= kApiRespMax + 320, "HTTP scratch capacity");
    char buffer_[kApiBodyMax + 1]; size_t headLen_ = 0;
    char method_[8]; char path_[kHttpPathMax + 1]; char query_[kHttpQueryMax + 1]; bool hasQuery_ = false;
    char token_[33];
    size_t bodyLen_ = 0, want_ = 0;
    bool fail(int status) { state_ = HttpState::Error; err_ = status; return false; }
    bool parseHead();
};

const char* httpReason(int status);
// Full response (head + body). Returns length, or 0 if it does not fit in cap.
size_t httpFormat(int status, const char* body, size_t bodyLen, char* out, size_t cap);
// Error response for transport-level failures (same JSON envelope as the API, Vietnamese message).
size_t httpFormatError(int status, char* out, size_t cap);

enum class HttpDispatch { Inline, DeferLogin, StopOnly };

class HttpExchange {
public:
    explicit HttpExchange(ApiHandler& api) : api_(api) {}
    void begin(uint32_t now);                                  // new connection
    bool feed(const uint8_t* d, size_t n, uint32_t now, HttpDispatch mode = HttpDispatch::Inline);
    bool pendingLogin() const { return pendingLogin_; }
    void dispatchLogin(uint32_t now); // worker owns this exchange until it sends the response
    bool poll(uint32_t now);                                   // timeouts
    bool ready() const { return ready_; }
    // The web page (flash, not copied) answers GET / without login; every command it sends still needs a session.
    void setPage(const char* html, size_t n) { page_ = html; pageLen_ = n; }
    const char* response() const { return parser_.buffer_; }
    size_t responseLen() const { return outLen_; }
    const char* tail() const { return page_; }                 // send right after response()
    size_t tailLen() const { return tailLen_; }
private:
    ApiHandler& api_; HttpRequestParser parser_;
    ApiResponse apiResp_; size_t outLen_ = 0; bool ready_ = false, pendingLogin_ = false;
    const char* page_ = nullptr; size_t pageLen_ = 0, tailLen_ = 0;
    void finish(uint32_t now);
};
}
